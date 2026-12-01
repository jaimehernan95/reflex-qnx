# Codelab: Building a Microsecond-Deterministic Surgical Safety Engine on QNX SDP 8.0

**Duration:** 35–45 minutes  
**Level:** Beginner to Intermediate Embedded / RTOS Developers  
**Target OS:** QNX Software Development Platform (SDP) 8.0 (QEMU `x86_64` or Raspberry Pi 5 `aarch64`)

---

## 1. What You Will Build & Learn

General-purpose operating systems optimize for average throughput—meaning a background log flush, garbage collector, or CPU spike can delay a critical control thread by **5 to 50 milliseconds**. In surgical robotics, autonomous braking, or industrial motion control, a 10 ms delay at feed speed can perforate a blood vessel.

In this codelab, you will build **ReflexOS** on **QNX SDP 8.0** and master five foundational QNX Neutrino microkernel primitives:

1. **Synchronous Message Passing (`MsgSend` / `MsgReceive` / `MsgReply`)** with **Priority Inheritance**.
2. **Kernel Timer & Hardware-Alert Pulses (`TimerCreate` + `SIGEV_PULSE_INIT` + `MsgSendPulse`)** for non-blocking 1 kHz deterministic control ticks, paired with `mlockall(MCL_CURRENT | MCL_FUTURE)` to eliminate page-fault jitter.
3. **Lock-Free POSIX Shared Memory (`shm_open("/reflex_shm")` + `mmap` + C11 `<stdatomic.h>`)** so the Priority-63 safety loop never performs blocking filesystem I/O.
4. **Custom QNX 8.0 Resource Managers (`dispatch_create_channel` + `resmgr_attach`)** that expose hardware sensors as standard POSIX device nodes (`/dev/surgical_sensor`), plus **`_PULSE_CODE_DISCONNECT` Microkernel Fault Isolation** when an AI node crashes.
5. **Cycle-Accurate Nanosecond Benchmarking (`ClockCycles()` + `SYSPAGE_ENTRY(qtime)->cycles_per_sec`)** under a 100% CPU stress storm alongside an empirical Priority-10 contention probe.

---

## 2. Prerequisites

1. Register for a free non-commercial **QNX Everywhere** license at [qnx.software](https://qnx.software/en/developers/get-started/qnx-everywhere).
2. Install **QNX Software Center** and add **QNX Software Development Platform 8.0** (`~/qnx800`), including **QNX SDP Host Tools (Linux 64-bit)**.
3. A Linux workstation or macOS with a lightweight Ubuntu 22.04 Lima VM / Docker container + QEMU.

Source your QNX SDP 8.0 environment before compiling:
```bash
source ~/qnx800/qnxsdp-env.sh
qcc -V
```

---

## 3. Step 1: Designing a Unified Pulse + Message Channel

In QNX Neutrino, threads don't share fragile global locks across components—they communicate over **Channels (`chid`)** and **Connections (`coid`)**. Better yet, a single QNX channel can receive **both**:
- **Asynchronous 8-byte Kernel Pulses** (`rcvid == 0`), such as periodic 1 kHz timer ticks or urgent hardware interrupts.
- **Synchronous Client Payloads** (`rcvid > 0`), where the client blocks in `MsgSend()` until the server computes a safe actuator command and calls `MsgReply()`.

To multiplex both on one channel, start your message `union` with `struct _pulse` (see [`include/reflex_protocol.h`](include/reflex_protocol.h)):

```c
#include <sys/neutrino.h>
#include <sys/iofunc.h>

#define PULSE_CODE_TIMER_TICK      (_PULSE_CODE_MINAVAIL + 1)
#define PULSE_CODE_FORCE_INTERRUPT (_PULSE_CODE_MINAVAIL + 2)
#define REFLEX_MSG_SENSOR_SAMPLE   (_IO_MAX + 0x101)

typedef union {
    struct _pulse pulse;
    struct {
        uint16_t type;
        uint16_t subtype;
        uint32_t reserved;
        reflex_sensor_sample_t sample;
    } msg;
} reflex_ipc_msg_t;
```

> **Why `> _IO_MAX`?** When you register a server in the QNX namespace via `name_attach()`, client `name_open()` calls send an `_IO_CONNECT` control message first. Keeping custom message types above `_IO_MAX` avoids collisions!

---

## 4. Step 2: Creating the Priority-63 Safety Island & 1 kHz Pulse Timer

Open [`target/reflex_safety_core.c`](target/reflex_safety_core.c). Notice three critical QNX 8.0 idioms:

### A. Enable QNX Priority Inheritance
```c
int chid = ChannelCreate(_NTO_CHF_UNBLOCK | _NTO_CHF_DISCONNECT);
```
By **omitting** `_NTO_CHF_FIXED_PRIORITY`, QNX automatically boosts or lowers server thread priority based on incoming messages—preventing classic **priority inversion** (the bug that famously reset NASA's Mars Pathfinder!).

### B. Arm a Monotonic Kernel Pulse Timer (`TimerCreate`)
Instead of calling `usleep(1000)` (which drifts over time), ask the QNX microkernel to deliver a priority-63 pulse every `1,000,000 ns`:

```c
int self_coid = ConnectAttach(0, 0, chid, _NTO_SIDE_CHANNEL, 0);

struct sigevent timer_ev;
SIGEV_PULSE_INIT(&timer_ev, self_coid, 63, PULSE_CODE_TIMER_TICK, 0);

int timer_id = TimerCreate(CLOCK_MONOTONIC, &timer_ev);

struct _itimer itime = {
    .nsec = 1000000ULL,          /* Initial expiration: 1 ms */
    .interval_nsec = 1000000ULL  /* Exact periodic interval: 1 ms */
};
TimerSettime(timer_id, 0, &itime, NULL);
```

### C. Measure Cycle-Accurate Jitter with `ClockCycles()`
```c
uint64_t cps = SYSPAGE_ENTRY(qtime)->cycles_per_sec;
int rcvid = MsgReceive(chid, &msg, sizeof(msg), &info);
uint64_t now_cycles = ClockCycles();
```
`ClockCycles()` reads the hardware Time Stamp Counter (`RDTSC` on x86_64, `CNTVCT_EL0` on ARM64) directly without blocking, letting you verify microsecond timing with nanosecond resolution!

---

## 5. Step 3: Writing a QNX 8.0 Resource Manager (`/dev/surgical_sensor`)

In QNX, device drivers aren't risky kernel modules that can panic the entire OS—they are isolated user-space **Resource Managers**!

In QNX SDP 8.0, use `dispatch_create_channel()` together with `iofunc_func_init()` and `resmgr_attach()` (see [`target/dev_surgical_sensor.c`](target/dev_surgical_sensor.c)):

```c
dispatch_t *dpp = dispatch_create_channel(-1, 0);

iofunc_func_init(_RESMGR_CONNECT_NFUNCS, &connect_funcs,
                 _RESMGR_IO_NFUNCS, &io_funcs);
io_funcs.read  = io_read_sensor;   /* Handles `cat /dev/surgical_sensor` */
io_funcs.write = io_write_sensor;  /* Handles `echo "SPIKE 8500" > /dev/surgical_sensor` */

iofunc_attr_init(&attr, S_IFNAM | 0666, NULL, NULL);
resmgr_attach(dpp, &resmgr_attr, "/dev/surgical_sensor",
              _FTYPE_ANY, 0, &connect_funcs, &io_funcs, &attr);
```

Once mounted, standard UNIX tools on QNX interact directly with your real-time surgical sensor:
```sh
# Inside your QNX 8.0 target shell:
cat /dev/surgical_sensor
# -> {"device":"/dev/surgical_sensor","seq":4812,"force_mn":1140,"tip_x_um":6120,"tip_y_um":7310,...}

echo "SPIKE 8500" > /dev/surgical_sensor
# -> Fires immediate MsgSendPulse(PULSE_CODE_FORCE_INTERRUPT) to reflex-safety-core!
```

---

## 6. Step 4: Compile, Boot on QEMU, and Torture-Test Under 100% CPU Load

1. **Compile with `qcc`**:
   ```bash
   ./scripts/qnx_docker_build.sh x86_64
   ```
   Note how `-lsocket` is passed for networking (`telemetry-bridge`) and `-lm` for kinematics (`dev-surgical-sensor`).

2. **Boot QNX 8.0 in QEMU & Deploy**:
   ```bash
   ./scripts/setup_and_boot_qemu.sh
   # In a second terminal:
   ./scripts/deploy_and_run.sh
   ```

3. **Open the Cockpit & Run the Stress Experiment**:
   ```bash
   node dashboard/server.mjs
   ```
   Visit `http://localhost:3000`:
   - Observe baseline `Safety Reflex Latency` and `1 kHz Timer Jitter (p99)`.
   - Click **🔥 Unleash 100% CPU Storm** (`cpu-storm-hog` spawns 4 threads at `SCHED_RR` Priority 10).
   - Click **⚡ Inject 8.5N Vessel Spike** — because `reflex-safety-core` runs at `SCHED_FIFO` Priority 63, the QNX 8.0 microkernel preempts the CPU storm in **microseconds**, halting and retracting the scalpel before vascular perforation!

---

## 7. Next Steps & Extensions
- Deploy `build/aarch64/*` (`./scripts/qnx_docker_build.sh aarch64`) onto a **Raspberry Pi 5** running QNX 8.0 and wire an SPI strain-gauge ADC into `dev_surgical_sensor.c`.
- Add **QNX Adaptive Partitioning (`aps`)** budgets so telemetry/UI processes have guaranteed minimum CPU shares even during fault storms.
