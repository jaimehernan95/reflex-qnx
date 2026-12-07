# ReflexOS `v0.1.0` Release Notes

**Release Tag:** `v0.1.0`  
**Target OS:** QNX Software Development Platform (SDP) 8.0 (`x86_64` QEMU & `aarch64le` Raspberry Pi 5)  
**License:** MIT

---

## Highlights

- **5-Process QNX SDP 8.0 Simplex Runtime-Assurance Stack** (`target/`):
  - `reflex-safety-core` (`SCHED_FIFO` Priority `63f`, `mlockall`, `_NTO_CHF_FIXED_PRIORITY`): Deterministic `1 kHz` monotonic kernel pulse loop (`TimerCreate` + `SIGEV_PULSE_INIT`), 2-stage `10.5 Hz` hand-tremor digital filter, Zeroing Control Barrier Function (ZCBF) virtual fixture, and `_PULSE_CODE_DISCONNECT` fail-safe latch.
  - `dev-surgical-sensor` (`SCHED_FIFO` Priority `55f` + dynamic Priority Inheritance): Native QNX 8.0 Resource Manager mounted at `/dev/surgical_sensor` supporting POSIX `read`, `write`, and typed `devctl()` I/O.
  - `ai-surgical-planner` (`SCHED_RR` Priority `20r`): Online 1D Kalman viscoelastic tissue-stiffness estimator and 2-layer `tanh` MLP velocity policy with adversarial rogue-dive fault injection (`+14.5 mm/s`).
  - `cpu-storm-hog` (`SCHED_RR` Priority `9r`): 4-thread CPU/cache stress generator + empirical contention stall probe communicating via lock-free POSIX shared memory (`/dev/shmem/reflex_shm`).
  - `telemetry-bridge` (`SCHED_RR` Priority `15r`): Non-interfering `30 Hz` JSON telemetry & command server over QNX `libsocket` (`TCP :7070`) with `1,000x` synchronous `MsgSend` RTT benchmarking.
- **Interactive Surgical Teleoperation & Telemetry Workstation** (`dashboard/`):
  - Zero-dependency Node.js SSE host server (`GET /healthz`, `GET /api/stream`, `POST /api/cmd`, `GET /api/csv`) with automatic standby sandbox fallback.
  - 60fps HTML5 Canvas workstation with Surgeon Teleoperation, Light/Dark clinical themes, side-by-side contended-stall breach comparison, and dual real-time oscilloscopes.
- **Reproducible Benchmarks & Hands-On Codelab**:
  - Preserved raw live QNX 8.0 logs (`benchmarks/`) and statistical methodology (`docs/BENCHMARKS.md`).
  - Step-by-step developer tutorial (`CODELAB.md`) and full architecture specification (`docs/ARCHITECTURE.md`).

---

## Known Limitations (`v0.1.0`)

1. **Nested QEMU Virtualization Tail Latency**: While best-case (`9.44–12.44 µs`) and storm median (`48.83 µs`) latencies are in the microsecond regime, running QEMU in software-emulated TCG mode on a non-RTOS laptop host introduces occasional multi-millisecond host-scheduler preemption spikes (`54.4 ms` window max). Hard deterministic WCET requires bare-metal deployment (e.g., Raspberry Pi 5 using the `ARCH=aarch64` build target).
2. **Simulated Viscoelastic Tissue & Strain Gauge Physics**: `dev-surgical-sensor` currently synthesizes 1D/2D viscoelastic tissue contact forces in software rather than reading a physical SPI/EtherCAT force-torque transducer.
3. **Research & Educational Scope**: ReflexOS is an open-source reference prototype built with the non-commercial *QNX Everywhere* license and is not certified for clinical human use.
