# ReflexOS Technical Architecture (`QNX SDP 8.0`)

## 1. Architectural Rationale: Why Simplex Runtime Assurance on QNX 8.0?

Autonomous surgical trajectories (neural policies, vision-guided resection) and human surgeon teleoperation share a fundamental verification problem: **the command source is non-deterministic**, whereas **vascular boundary safety requires deterministic microsecond bounds**.

ReflexOS implements Dr. Lui Sha's **Simplex Architecture** natively on the **QNX SDP 8.0 (Neutrino) microkernel** by partitioning the system into isolated user-space processes across strict preemptive priority tiers:

```mermaid
flowchart TB
    subgraph QNX["QNX SDP 8.0 Microkernel Target (procnto-smp-instr)"]
        direction LR
        RM["dev-surgical-sensor<br/>SCHED_FIFO 55f<br/>Resource Manager<br/>/dev/surgical_sensor"]
        AI["ai-surgical-planner<br/>SCHED_RR 20r<br/>1D Kalman Stiffness +<br/>2-Layer tanh MLP"]
        SC["reflex-safety-core<br/>SCHED_FIFO 63f + mlockall()<br/>_NTO_CHF_FIXED_PRIORITY<br/>1kHz Pulse + LPF + ZCBF"]
        SHM[("POSIX Shared Memory<br/>/dev/shmem/reflex_shm<br/>C11 Lock-Free Atomics")]
        HOG["cpu-storm-hog<br/>SCHED_RR 9r<br/>4x Stress Workers +<br/>1kHz Contention Probe"]
        TB["telemetry-bridge<br/>SCHED_RR 15r<br/>TCP :7070 Server"]

        RM -- "1. devctl(DCMD_REFLEX_GET_SAMPLE)" --> AI
        AI -- "2. MsgSend(REFLEX_MSG_AI_PROPOSAL)" --> SC
        AI -. "Crash -> _PULSE_CODE_DISCONNECT" .-> SC
        RM -- "3. MsgSend(SENSOR_SAMPLE @ 1kHz)" --> SC
        RM -. "Urgent -> MsgSendPulse(FORCE_IRQ)" .-> SC
        SC -- "4. MsgReply(Clamped Safe Velocity)" --> RM
        HOG -- "atomic_store(stall_ns, iters)" --> SHM
        SHM -- "atomic_load(relaxed)" --> SC
        TB -- "MsgSend(GET_TELEMETRY @ 30Hz)" --> SC
        TB -- "POSIX write(/dev/surgical_sensor)" --> RM
    end

    subgraph HOST["Host Workstation (Node.js + HTML5 Canvas)"]
        SRV["dashboard/server.mjs<br/>TCP :7070 Client + SSE /api/stream"]
        UI["Surgical Teleop Canvas,<br/>Jitter Oscilloscope & CSV Logger"]
        SRV <--> UI
    end

    TB <== "Newline-Delimited JSON / Fault & Teleop Cmds" ==> SRV
```

---

## 2. Five-Process Decomposition & Priority Hierarchy

| Process Binary | Source File | Policy & Priority | Memory / Channel Flags | Responsibility |
| :--- | :--- | :--- | :--- | :--- |
| `reflex-safety-core` | `target/reflex_safety_core.c` | `SCHED_FIFO` **63f** | `mlockall(MCL_CURRENT \| MCL_FUTURE)`, `_NTO_CHF_FIXED_PRIORITY` | Deterministic `1 kHz` safety gate, hand-tremor LPF, Zeroing Control Barrier Function (ZCBF), `_PULSE_CODE_DISCONNECT` crash latch, `ClockCycles()` timing. |
| `dev-surgical-sensor` | `target/dev_surgical_sensor.c` | `SCHED_FIFO` **55f** (kinematics) / Dynamic PI (I/O) | `dispatch_create_channel(-1, 0)`, `resmgr_attach` | Exposes `/dev/surgical_sensor` for POSIX `read`/`write`/`devctl`; runs `1 kHz` tissue viscoelastic kinematics & stamps `ClockCycles()` at sample acquisition. |
| `ai-surgical-planner` | `target/ai_surgical_planner.c` | `SCHED_RR` **20r** | Standard user-space | Polls `/dev/surgical_sensor` via `devctl()`, updates an online 1D Kalman stiffness filter, and submits `50 Hz` neural trajectory velocity proposals (including adversarial `+14.5 mm/s` rogue dive injections). |
| `telemetry-bridge` | `target/telemetry_bridge.c` | `SCHED_RR` **15r** | QNX `libsocket` (`TCP_NODELAY`) | Queries telemetry at `30 Hz`, runs on-demand `1,000x` synchronous `MsgSend` RTT benchmarks, and forwards operator commands over TCP `:7070`. |
| `cpu-storm-hog` | `target/cpu_storm_hog.c` | `SCHED_RR` **9r** | `shm_open` + `mmap` | Runs 4 FPU/cache-thrashing threads below `sshd` (`10r`) plus a 5th `1 kHz` periodic probe measuring empirical low-priority scheduling stall (`contended_stall_ns`). |

---

## 3. Communication Channels & Real-Time Design Decisions

### 3.1 Multiplexing Kernel Pulses and Synchronous IPC (`include/reflex_protocol.h`)
`reflex-safety-core` processes all events on a single QNX channel (`chid`) without polling threads or mutex contention. Its message `union` begins with `struct _pulse`, allowing `MsgReceive()` to multiplex:
- **`rcvid == 0` (Non-blocking 8-byte Kernel Pulses)**:
  - `PULSE_CODE_TIMER_TICK`: Delivered every `1,000,000 ns` (`1 kHz`) by `TimerCreate(CLOCK_MONOTONIC, &sigev)` configured with `SIGEV_PULSE_INIT` at Priority `63`.
  - `PULSE_CODE_FORCE_INTERRUPT`: Urgent out-of-band over-force alert sent via `MsgSendPulse()` when an operator writes `SPIKE` to `/dev/surgical_sensor`.
  - `_PULSE_CODE_DISCONNECT`: Delivered automatically by the QNX microkernel if `ai-surgical-planner` crashes (`slay -f ai-surgical-planner`). If `msg.pulse.scoid == ai_scoid`, `reflex-safety-core` latches `ARM_STATE_RETRACTED_SAFE` (`0 mm/s`) immediately.
- **`rcvid > 0` (Synchronous Client `MsgSend` -> `MsgReply`)**:
  - Custom message IDs start at `_IO_MAX + 0x101` so they never collide with QNX GNS `_IO_CONNECT` handshakes during `name_open()`.

### 3.2 Preventing Priority Demotion with `_NTO_CHF_FIXED_PRIORITY`
By default on QNX Neutrino, receiving a message adjusts the server thread's priority to match the client thread's priority (Priority Inheritance). While desirable on shared drivers like `/dev/surgical_sensor` (where `pidin` confirms the dispatch thread dynamically tracks client priority `20r`), omitting `_NTO_CHF_FIXED_PRIORITY` on `reflex-safety-core` (`63f`) caused `telemetry-bridge` (`15r`) queries to demote the safety server to `15r` between pulses!

Passing `_NTO_CHF_FIXED_PRIORITY` to `ChannelCreate()` on `reflex-safety-core` pins the safety island strictly at **`63f RECEIVE`** regardless of lower-priority telemetry readers.

### 3.3 Zero-I/O Critical Path via Lock-Free Shared Memory (`/reflex_shm`)
Calling `fopen()` or `read()` inside a `SCHED_FIFO` Priority-63 loop sends synchronous IPC messages to lower-priority filesystem drivers, risking priority inversion. ReflexOS eliminates all filesystem syscalls from the real-time loop by mapping `/dev/shmem/reflex_shm` (`shm_open` + `mmap`) and reading/writing C11 `atomic_ullong` counters with `memory_order_relaxed`.

---

## 4. Safety Filter & Tremor Cancellation Mathematics

### 4.1 Zeroing Control Barrier Function (ZCBF)
Let $y \in \mathbb{R}$ denote scalpel tip depth ($\mu\text{m}$), with critical carotid artery wall at $y_{\text{artery}} = 12{,}000\;\mu\text{m}$ and hard safety barrier at $y_{\text{barrier}} = 10{,}800\;\mu\text{m}$ ($1.2\;\text{mm}$ safety margin). Define the barrier function:

$$h(y) = y_{\text{barrier}} - y$$

Forward invariance of the safe set $\mathcal{C} = \{y : h(y) \ge 0\}$ requires $\dot{h}(y) + \alpha\,h(y) \ge 0 \implies \dot{y} \le \alpha\,h(y)$ ($\alpha = 0.85\;\text{s}^{-1}$). On every `1 kHz` sensor sample, `reflex-safety-core` enforces:
1. **Hard Force Reflex**: If $F \ge 2{,}500\;\text{mN}$ (`2.50 N`), latch `ARM_STATE_EMERGENCY_HALT` and command immediate retraction ($v_{\text{cmd}} = -9{,}000\;\mu\text{m/s}$).
2. **Adversarial AI Veto**: If `ai_rogue_active` ($v_{\text{AI}} = +14{,}500\;\mu\text{m/s}$) approaches within $h(y) \le 3{,}200\;\mu\text{m}$, veto the dive, increment `ai_vetoes_count`, and retract at $-9{,}000\;\mu\text{m/s}$.
3. **Continuous ZCBF / Virtual Fixture Clamp**: Otherwise clamp $v_{\text{cmd}} = \min\!\big(v_{\text{req}},\, \alpha\,h(y)\big)$, preventing both autonomous AI policies and human teleoperation slips from crossing $10.8\;\text{mm}$.

### 4.2 1 kHz Physiological Hand-Tremor Cancellation
In `OP_MODE_SURGEON_TELEOP`, raw cursor coordinates $(x_{\text{raw}}, y_{\text{raw}})$ coupled with `8–12 Hz` physiological hand tremor ($\pm 350\;\mu\text{m}$) pass through a 2-stage cascaded first-order IIR low-pass filter updated deterministically on every `1 kHz` kernel timer pulse ($\alpha_{\text{lpf}} = 0.022$, $f_c \approx 3.5\;\text{Hz}$):

$$z_1[k] = z_1[k-1] + \alpha_{\text{lpf}}\big(u[k] - z_1[k-1]\big), \qquad z_2[k] = z_2[k-1] + \alpha_{\text{lpf}}\big(z_1[k] - z_2[k-1]\big)$$

---

## 5. Host Surgical Workstation (`dashboard/`)
- **`dashboard/server.mjs`**: Zero-dependency Node.js v22 process maintaining a persistent TCP socket (`127.0.0.1:7070`) to QNX `telemetry-bridge`, broadcasting JSON frames over HTTP Server-Sent Events (`GET /api/stream`), forwarding control/fault commands (`POST /api/cmd`), serving `GET /healthz`, and exporting recorded CSV logs (`GET /api/csv`). When TCP `:7070` is unreachable, it runs a clearly badged `STANDBY PREVIEW` sandbox so UI/CI tests require zero hardware.
- **`dashboard/public/`**: 60fps HiDPI HTML5 Canvas rendering the 2-link surgical manipulator, raw tremor crosshair, untrusted AI vector, contended-stall ghost scalpel, and dual real-time latency/velocity oscilloscopes.
