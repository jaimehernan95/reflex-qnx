# ReflexOS Performance Validation & Benchmark Methodology (`QNX SDP 8.0`)

All raw, unaltered benchmark artifacts captured from a live **QNX SDP 8.0 (`QNX qnxqemu 8.0.0 x86_64`)** target are preserved in [`benchmarks/`](../benchmarks/):
- [`benchmarks/qnx800_system_info.log`](../benchmarks/qnx800_system_info.log) — `uname -a`, `pidin info`, `file` ELF verification (`x86_64` & `aarch64`), `/dev/surgical_sensor` output, and `pidin` thread priorities.
- [`benchmarks/qnx800_raw_samples.jsonl`](../benchmarks/qnx800_raw_samples.jsonl) — 95 newline-delimited JSON frames (`live_qnx: true`) across 3 controlled trials of Idle, CPU Storm + Rogue AI Dive, CPU Storm + 8.5N Sensor Spike, and Process Crash Isolation.
- [`benchmarks/qnx800_telemetry_export.csv`](../benchmarks/qnx800_telemetry_export.csv) — Direct CSV export from `/api/csv`.

Re-run the entire multi-trial benchmark suite anytime with:
```bash
./scripts/run_qnx_benchmarks.sh
```

---

## 1. Test Environment & Conditions

| Layer | Specification |
| :--- | :--- |
| **Target RTOS** | **QNX SDP 8.0.0** (`QNX qnxqemu 8.0.0 2026/06/05-16:26:03EDT x86pc x86_64`, `procnto-smp-instr`) |
| **Cross-Compiler** | QNX `qcc 12.2.0` (`-Vgcc_ntox86_64 -O2` and `-Vgcc_ntoaarch64le -O2`) |
| **Virtual Target Config** | QEMU `6.2.0` (`-smp 2 -m 1536M`, TCG software translation, `virtio-net-pci`, PIIX4 IDE) |
| **Linux Build/QEMU Host** | Ubuntu 22.04 LTS (`2 vCPUs, 3 GiB RAM`) via Apple `Virtualization.framework` (`vz`) |
| **Physical Hardware** | Dual-Core Intel Core i5-7360U @ `2.30 GHz` (`SYSPAGE_ENTRY(qtime)->cycles_per_sec = 2,319,095,995 Hz`), `8 GB RAM`, macOS `13.7.8` |

---

## 2. Measurement Methodology

1. **Sensor-to-Actuator Safety Reflex (`reflex_ns`)**:
   - Inside `dev-surgical-sensor` (`SCHED_FIFO` Prio `55f`), `sample.timestamp_cycles = ClockCycles()` reads the 64-bit hardware Time Stamp Counter (`RDTSC`) immediately prior to `MsgSend(g_safety_coid, ...)`.
   - Inside `reflex-safety-core` (`SCHED_FIFO` Prio `63f`, `mlockall`, `_NTO_CHF_FIXED_PRIORITY`), after evaluating the Zeroing Control Barrier Function (ZCBF) and force limits, `reply_cycles = ClockCycles()` is sampled right before `MsgReply()`.
   - Elapsed cycles are converted to nanoseconds without 64-bit overflow using `SYSPAGE_ENTRY(qtime)->cycles_per_sec`.
2. **Synchronous `MsgSend` Round-Trip Benchmark (`ipc_rtt_ns`)**:
   - When `BENCH` is invoked, `telemetry-bridge` executes `1,000` back-to-back synchronous `MsgSend`/`MsgReply` transactions to `reflex-safety-core` and divides total `ClockCycles()` duration by `1,000`.
3. **Contended Low-Priority Scheduling Stall (`contended_stall_ns`)**:
   - Inside `cpu-storm-hog` (`SCHED_RR` Prio `9r`), a dedicated probe thread requests a `1.000 ms` (`1,000,000 ns`) `nanosleep()` while 4 sibling worker threads thrash a `64 KiB` buffer and FPU at the same priority (`9r`), recording `elapsed_ns - 1,000,000 ns` into lock-free shared memory (`/dev/shmem/reflex_shm`).

---

## 3. Repeatable 3-Trial Results (`benchmarks/qnx800_raw_samples.jsonl`)

| Benchmark Condition | Samples ($n$) | Best-Case Reflex | Median Reflex | p95 Reflex | Window Max (Nested TCG*) | Median `MsgSend` RTT | Contended Prio-9 Stall (Median / Peak) | Arterial Breaches (QNX) |
| :--- | :---: | :---: | :---: | :---: | :---: | :---: | :---: | :---: |
| **Idle Baseline** (`STORM 0`, 3 trials) | 30 | **13.53 µs** *(9.44 µs abs min)* | **73.76 µs** | **353.43 µs** | 7,001.25 µs | 280.12 µs | 1.31 ms / 24.40 ms | **0** |
| **CPU Storm + Rogue AI Dive** (`+14.5 mm/s`, 3 trials) | 30 | **12.73 µs** | **53.92 µs** | **1,658.41 µs** | 54,398.47 µs | 255.41 µs | **13.32 ms / 495.96 ms** | **0** *(3,606 vetoes)* |
| **CPU Storm + 8.5N Spike** (`/dev/surgical_sensor`, 3 trials) | 30 | **12.44 µs** | **48.83 µs** | **148.50 µs** | 54,398.47 µs | 255.41 µs | **13.99 ms / 495.96 ms** | **0** |
| **AI Crash Isolation** (`slay -f ai-surgical-planner`) | 5 | **12.44 µs** | **73.15 µs** | **88.77 µs** | 54,398.47 µs | 255.41 µs | 1.63 ms / 495.96 ms | **0** *(1 crash latched)* |

---

## 4. Engineering Interpretation: Best-Case Latency vs. Worst-Case Guarantees

A rigorous real-time evaluation must separate **best-case / median throughput** from **hard worst-case execution time (WCET) guarantees**:

1. **Why QNX Priority Preemption Works Under Saturation (`48.8 µs` vs. `13,990 µs`)**:
   - Inside the QNX 8.0 guest, saturating all virtual cores with 4 compute threads at `SCHED_RR` Priority `9r` causes a peer `9r` control loop to stall by a median of **`13.99 ms`** (and up to **`495.96 ms`**).
   - Over the exact same stress window, `reflex-safety-core` (`SCHED_FIFO` Priority `63f`) preempts the `9r` workers immediately, maintaining a **`48.83 µs` median** (`148.50 µs` p95 during spike trials) — a **`286x` median latency advantage**.
2. **Why `Window Max` Reached `54.4 ms` in Emulated QEMU (`*` Known Virtualization Limitation)**:
   - These benchmarks ran inside **nested virtualization without hardware KVM passthrough** (macOS non-RTOS host $\rightarrow$ Linux `vz` VM $\rightarrow$ QEMU TCG software instruction translation on a 2-core laptop).
   - Whenever the host macOS or Ubuntu scheduler briefly preempts QEMU's user-space vCPU thread, the hardware Time Stamp Counter (`ClockCycles()`) continues advancing in wall-clock time while the emulated QNX guest vCPU is paused by the host OS.
   - **Implication for Hard Real-Time Guarantees**: True bounded microsecond WCET requires **bare-metal hardware** (such as **Raspberry Pi 5**, supported out-of-the-box via `./scripts/qnx_docker_build.sh aarch64`) or a Type-1 **QNX Hypervisor** target—never a general-purpose host OS running software-emulated QEMU.
