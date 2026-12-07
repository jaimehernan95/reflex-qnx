# Contributing to ReflexOS

Thank you for your interest in contributing to **ReflexOS** (`reflex-qnx`), an open-source QNX SDP 8.0 Simplex Runtime-Assurance reference workstation for surgical robotics and embodied AI.

## Development Setup

### 1. Host Workstation Only (Zero QNX Hardware / Zero Keys Required)
You can develop and test the Node.js telemetry bridge and HTML5 surgical workstation locally on macOS, Linux, or Windows:

```bash
node dashboard/server.mjs
# Open http://localhost:3000 (runs in clearly labeled Standby Sandbox mode until QNX :7070 connects)
```

### 2. Full QNX SDP 8.0 Target Build & QEMU Execution
1. Claim a free non-commercial **QNX Everywhere** license and install **QNX SDP 8.0** (`~/qnx800`).
2. Cross-compile all 5 QNX target binaries (`x86_64` and `aarch64`):
   ```bash
   ./scripts/qnx_docker_build.sh x86_64
   ./scripts/qnx_docker_build.sh aarch64
   ```
3. Boot QNX 8.0 in QEMU and deploy:
   ```bash
   ./scripts/setup_and_boot_qemu.sh
   # In a second terminal:
   ./scripts/deploy_and_run.sh
   ```

## Real-Time Safety Rules for Pull Requests
- **Zero blocking I/O in `reflex-safety-core`**: Never add filesystem `open`/`read`/`write`, dynamic `malloc`, or network socket calls inside the `SCHED_FIFO` Priority-63 `MsgReceive` loop. Use lock-free POSIX shared memory (`/reflex_shm`) or bounded synchronous QNX IPC.
- **Compiler Cleanliness**: All C sources in `target/` must compile with `-Wall -Wextra -std=gnu11` under `qcc` with zero warnings.
- **No Secrets or Tracked Binaries**: Never commit myQNX credentials, SSH keys, `.env` files, or compiled `build/` artifacts.
