# ReflexOS — Professional Demonstration, Devpost Pitch & Video Runbook

> **QNX Hackathon Official Video Rules Check:**
> - **Length:** Strictly **under 3 minutes** (target **2:20**). Judges are not required to watch past `3:00`.
> - **Visibility:** Uploaded to **YouTube** and set to **`Public`** *(verify in an Incognito window!)*.
> - **IP & Audio:** **Voiceover only — zero background music** and **zero third-party logos/trademarks** visible in tabs or desktop.

---

## 1. Pre-Recording Setup (5 Minutes Before Take 1)

### Terminal & Browser Split Layout (`1920x1080 @ 30fps MP4`)
1. **Left 40% of Screen — Live QNX SDP 8.0 SSH Terminal (`16pt` font)**:
   ```bash
   # Ensure QNX QEMU + Workstation are running:
   "$HOME/.local/bin/limactl" start qnx-host
   ./scripts/setup_and_boot_qemu.sh          # Tab 1 (QEMU console)
   ./scripts/deploy_and_run.sh               # Tab 2 (Deploy)
   node dashboard/server.mjs                 # Tab 3 (Host Workstation on :3000)

   # Open clean interactive QNX 8.0 shell for the recording:
   "$HOME/.local/bin/limactl" shell qnx-host sshpass -p qnxuser ssh -p 2222 -o StrictHostKeyChecking=no qnxuser@127.0.0.1
   ```
2. **Right 60% of Screen — ReflexOS Workstation (`http://localhost:3000` at `125%` Zoom)**:
   - Confirm top-right status pill reads **`LIVE: QNX SDP 8.0 MICROKERNEL (x86_64 QEMU • :7070)`**.
   - Hide browser bookmarks bar, close unrelated tabs, and enable **macOS Focus / Do Not Disturb**.

### Mandatory 10-Second Audio Check (Avoid Bluetooth Mic Muffle)
- Do **not** use Bluetooth earbuds as both speaker and microphone on macOS (forces 8 kHz phone-call audio). Use wired headphones/mic, or set **Input = MacBook Microphone** with speakers muted.
- Record a 10-second test clip first and play it back to confirm crisp voice and zero fan/room echo.
- Record in **`1080p 30fps MP4`** (~45 MB for 2.5 mins; uploads to YouTube in <60 seconds). Cap at **3 takes max**.

---

## 2. Timed 2m25s Demo Video Script (Show, Never Slides-Only)

### `0:00 – 0:30` | Visceral Hook & Live QNX 8.0 Proof
- **On Screen:** In the left QNX 8.0 terminal, run:
  ```sh
  uname -a
  ls -l /dev/surgical_sensor /dev/shmem/reflex_shm
  cat /dev/surgical_sensor
  echo qnxuser | sudo -S pidin | grep -E "pid|reflex|surgical|storm|telemetry"
  ```
- **Voiceover:**
  > *"In autonomous and teleoperated surgery, a 20-millisecond operating-system scheduling stall under CPU load lets a moving scalpel perforate a carotid artery. Microseconds are the difference between a safe stop and vascular injury. This is **ReflexOS** running live on **QNX SDP 8.0**: a five-process Simplex Runtime-Assurance workstation where `reflex-safety-core` runs memory-locked at `SCHED_FIFO` Priority 63 alongside our custom `/dev/surgical_sensor` QNX Resource Manager."*

### `0:30 – 1:05` | Live Surgeon Teleoperation & 1 kHz Tremor Filter
- **On Screen:** Click **Surgeon Teleop (Drag Canvas)** on `localhost:3000`. Drag the scalpel across the tissue layer and intentionally pull the cursor down past the `12.0 mm` red carotid artery line.
- **Voiceover:**
  > *"In Surgeon Teleop mode, our amber crosshair shows raw human hand input shaking with 10.5 Hz physiological tremor. Inside QNX, a deterministic 1 kHz `TimerCreate` kernel pulse loop filters out that tremor and enforces a 10.8-millimeter Zeroing Control Barrier Virtual Fixture. Even when my hand slips past the artery wall, the contended twin breaches while QNX holds arterial breaches at zero."*

### `1:05 – 1:50` | 100% CPU Stress + Adversarial Rogue AI Veto + Crash Isolation
- **On Screen:**
  1. Click **Autonomous AI Co-Pilot**, then click **Toggle 100% CPU Stress Storm** (`4 threads @ Priority 9r`).
  2. Click **Inject Rogue AI Dive (+14.5 mm/s)** — point out the amber velocity spike clamped/vetoed by the teal QNX ZCBF curve.
  3. In the left QNX terminal, type:
     ```sh
     echo "SPIKE 8500" > /dev/surgical_sensor
     echo qnxuser | sudo -S slay -f ai-surgical-planner
     ```
- **Voiceover:**
  > *"Now let's torture-test QNX 8.0. With four background threads thrashing CPU and cache, our Priority-9 contention probe stalls over 20 milliseconds—yet QNX preempts it so Priority 63 reacts in tens of microseconds. When our Priority-20 neural planner hallucinates a +14.5 mm/s dive toward the artery, QNX vetoes it before boundary contact. Writing an 8.5-Newton spike directly to `/dev/surgical_sensor` triggers an instant `MsgSendPulse` retraction, and killing `ai-surgical-planner` with `slay` delivers `_PULSE_CODE_DISCONNECT`, latching a zero-velocity fail-safe hold without dropping a single sensor sample."*

### `1:50 – 2:25` | Architecture Under the Hood & Measured Benchmarks
- **On Screen:** Click **Run 1,000x MsgSend Benchmark**, open **Safety Audit**, and briefly flash the architecture diagram in `README.md` / `docs/ARCHITECTURE.md`.
- **Voiceover:**
  > *"Every number is measured via hardware `ClockCycles()` and exported as raw JSONL and CSV in our repository—demonstrating best-case microsecond reaction on QNX 8.0, lock-free `/reflex_shm` shared memory with zero blocking I/O in the safety loop, and cross-compilation for both `x86_64` and `aarch64` Raspberry Pi 5 targets. ReflexOS shows how QNX 8.0 enables medical robotics teams to deploy modern embodied AI safely today."*

---

## 3. Two-Minute Live Judge Q&A Talking Points

1. **Why existing general-purpose stacks fail:** Linux + ROS2 surgical prototypes mix AI inference, logging, and control on shared schedulers where cache/page-fault contention introduces multi-millisecond tail latency—making formal runtime assurance of neural planners impossible.
2. **Hardest real-time bug caught on QNX 8.0:** Live `pidin` inspection revealed that omitting `_NTO_CHF_FIXED_PRIORITY` on our Priority-63 safety channel allowed `telemetry-bridge` (`15r`) `MsgSend` calls to dynamically demote the safety server to `15r` via server priority-inheritance! Pinning `reflex-safety-core` with `_NTO_CHF_FIXED_PRIORITY` while preserving Priority Inheritance on `/dev/surgical_sensor` solved the tail-latency spike cleanly.
3. ** Best-case vs. Worst-case Honesty:** On a MacBook running QNX 8.0 inside nested QEMU TCG software emulation, we observe **`~9–15 µs` best-case** and **`~40–180 µs` median** `MsgSend` sensor-to-actuator reaction, whereas occasional multi-millisecond host-OS hypervisor preemption spikes are an artifact of non-RTOS host virtualization—not the QNX microkernel—which disappears on bare-metal ARM64 (`Raspberry Pi 5`) where our `gcc_ntoaarch64le` binaries deploy directly.

---

## 4. T-Minus-90-Minute Submission Countdown

| Time Remaining | Milestone |
| :--- | :--- |
| **T - 90m** | Code freeze (`v0.1.0` tagged). Push to public GitHub repo and confirm green CI badge. |
| **T - 70m** | Set `localhost:3000` zoom to `125%`, enable Focus Mode, run 10-second audio check. |
| **T - 55m** | Record 2m25s demo (`1080p 30fps MP4`, max 3 takes). |
| **T - 35m** | Upload to **YouTube (`Public`)** — copy permanent YouTube URL immediately. |
| **T - 20m** | Paste GitHub URL, YouTube URL, Codelab URL (`.../blob/main/CODELAB.md`), and Devpost text; **click Submit early** (you can edit until deadline). |
| **T - 10m** | Open an **Incognito browser window** and test: Devpost page, public GitHub repo (`LICENSE` visible in About), `CODELAB.md` link, and public YouTube video playback with audio. |
