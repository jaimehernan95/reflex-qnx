# ReflexOS — QNX 8.0 Simplex Runtime-Assurance Workstation for Surgical AI

[![License: MIT](https://img.shields.io/badge/License-MIT-0d9488.svg)](LICENSE)
[![PRs Welcome](https://img.shields.io/badge/PRs-welcome-059669.svg)](CONTRIBUTING.md)
[![CI](https://github.com/jaimehernan95/reflex-qnx/actions/workflows/ci.yml/badge.svg)](https://github.com/jaimehernan95/reflex-qnx/actions/workflows/ci.yml)
[![Target RTOS](https://img.shields.io/badge/RTOS-QNX%20SDP%208.0-0284c7.svg)](https://qnx.software/en/developers/get-started/qnx-everywhere)
[![Deploy to Render](https://render.com/images/deploy-to-render-button.svg)](https://render.com/deploy)

![ReflexOS QNX SDP 8.0 Simplex Runtime-Assurance Architecture](docs/assets/demo.svg)

> **When an autonomous surgical AI policy hallucinates or a background task saturates the CPU, milliseconds cause vascular perforation — microseconds prevent it.**
>
> **ReflexOS** is a **5-process QNX SDP 8.0 Simplex Runtime-Assurance Workstation** that cages both an **Autonomous Neural Trajectory Planner** (`SCHED_RR` Prio `20r`) and **Live Surgeon Teleoperation** inside a memory-locked **`SCHED_FIFO` Priority-63 QNX Safety Island**. Tested live on `QNX 8.0.0`, ReflexOS filters `10.5 Hz` physiological hand tremor at `1 kHz`, vetoes `+14.5 mm/s` rogue AI dives via a Zeroing Control Barrier Function (ZCBF), and reacts in **`12.44 µs` best-case / `48.83 µs` median** under a 4-thread CPU stress storm (`286x` faster than a contended `13.99 ms` low-priority control loop).

---

## 30-Second Quickstart

### Option A: Instant Workstation Sandbox (Zero QNX Hardware / Zero API Keys)
```bash
git clone https://github.com/jaimehernan95/reflex-qnx.git
cd reflex-qnx
node dashboard/server.mjs
# Open http://localhost:3000 (runs in clearly labeled Standby Preview until QNX TCP :7070 connects)
```

### Option B: Full QNX SDP 8.0 Cross-Compile + Live QEMU Execution
Requires **QNX SDP 8.0** (*QNX Everywhere* license) installed at `~/qnx800` on Linux or macOS (via Lima `qnx-host` VM):
```bash
# 1. Cross-compile all 5 QNX 8.0 ELF binaries (x86_64 QEMU & aarch64 Raspberry Pi 5):
./scripts/qnx_docker_build.sh x86_64
./scripts/qnx_docker_build.sh aarch64

# 2. Boot official QNX SDP 8.0 Quickstart image in QEMU (SSH :2222, Telemetry :7070):
./scripts/setup_and_boot_qemu.sh

# 3. Deploy & start the 5-process Simplex stack on QNX 8.0:
./scripts/deploy_and_run.sh

# 4. Launch the 60fps Surgical Workstation at http://localhost:3000:
node dashboard/server.mjs
```

---

## Documentation & Verification Index

| Document | Contents |
| :--- | :--- |
| **[`docs/ARCHITECTURE.md`](docs/ARCHITECTURE.md)** | 5-process decomposition, QNX IPC channels, `_NTO_CHF_FIXED_PRIORITY` vs. Priority Inheritance, `/reflex_shm` atomics, ZCBF & `1 kHz` LPF math |
| **[`docs/BENCHMARKS.md`](docs/BENCHMARKS.md)** | 3-trial live QNX 8.0 latency results, `ClockCycles()` methodology, and honest separation of best-case/median vs. nested-QEMU WCET limits |
| **[`benchmarks/`](benchmarks/)** | Raw unaltered `qnx800_system_info.log`, `qnx800_raw_samples.jsonl` (95 live frames), and `qnx800_telemetry_export.csv` |
| **[`CODELAB.md`](CODELAB.md)** | Step-by-step 40-minute tutorial building QNX 8.0 Resource Managers, Pulses, and Simplex AI shields |
| **[`docs/DEMO_GUIDE.md`](docs/DEMO_GUIDE.md)** | Timed `< 3 min` YouTube demo script, judge Q&A talking points, and pre-submission checklist |
| **[`docs/RELEASE_v0.1.0.md`](docs/RELEASE_v0.1.0.md)** | Version `v0.1.0` release summary and known limitations |

---

## Repository Layout

```text
reflex-qnx/
├── include/reflex_protocol.h       # Unified QNX Pulse + MsgSend union, devctl codes & /reflex_shm atomics
├── target/
│   ├── reflex_safety_core.c        # SCHED_FIFO 63f safety island: mlockall, 1kHz pulse, LPF, ZCBF & crash latch
│   ├── dev_surgical_sensor.c       # SCHED_FIFO 55f QNX Resource Manager (/dev/surgical_sensor)
│   ├── ai_surgical_planner.c       # SCHED_RR 20r 1D Kalman stiffness filter + 2-layer tanh MLP planner
│   ├── cpu_storm_hog.c             # SCHED_RR 9r 4-thread CPU/cache hog + empirical contention stall probe
│   └── telemetry_bridge.c          # SCHED_RR 15r QNX libsocket TCP :7070 server & 1,000x MsgSend benchmark
├── qnx_config/
│   ├── reflex_surgical.build       # QNX 8.0 IFS startup integration snippet
│   └── start_reflex_target.sh      # Target process supervisor & pidin verification script
├── dashboard/                      # Zero-dependency Node.js SSE bridge + 60fps HTML5 Surgical Workstation
├── scripts/                        # Automated qcc cross-build, QEMU boot, SSH deploy & benchmark runner
├── benchmarks/                     # Preserved raw QNX 8.0.0 telemetry logs (JSONL, CSV, pidin)
└── docs/                           # Architecture, benchmark methodology, demo script & animated SVG
```

---

## Evidence of QNX 8.0 Use (Quick Reviewer Map)

- **Custom QNX 8.0 Resource Manager**: [`target/dev_surgical_sensor.c`](target/dev_surgical_sensor.c) (`dispatch_create_channel`, `iofunc_func_init`, `resmgr_attach("/dev/surgical_sensor")`, `io_read_sensor`, `io_write_sensor`, `io_devctl_sensor`).
- **Preemptive Microkernel IPC & Pulses**: [`target/reflex_safety_core.c`](target/reflex_safety_core.c) (`ChannelCreate` with `_NTO_CHF_FIXED_PRIORITY`, `name_attach`, `TimerCreate(CLOCK_MONOTONIC)` + `SIGEV_PULSE_INIT`, `MsgSend`/`MsgReceive`/`MsgReply`, `MsgSendPulse`, `_PULSE_CODE_DISCONNECT`).
- **Lock-Free Shared Memory & Memory Locking**: `shm_open("/reflex_shm")` + `mmap` + `mlockall(MCL_CURRENT | MCL_FUTURE)` eliminating filesystem I/O from the Priority-63 loop.
- **Hardware Cycle Timing**: `ClockCycles()` + `SYSPAGE_ENTRY(qtime)->cycles_per_sec` (`2.32 GHz` TSC).

---

## Disclaimer & License
ReflexOS is an open-source research and hackathon prototype built with QNX SDP 8.0 (non-commercial *QNX Everywhere* license) and is not a certified medical device. Released under the [MIT License](LICENSE).
