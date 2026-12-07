#!/usr/bin/env bash
# ReflexOS — Repeatable QNX SDP 8.0 Benchmark & Raw Evidence Collector
# Captures unaltered QNX target system metadata, raw JSONL frames across Idle / CPU Storm /
# Rogue AI / Crash Isolation phases, and CSV export into benchmarks/.
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
BENCH_DIR="$PROJECT_DIR/benchmarks"
LIMACTL="${LIMACTL:-$HOME/.local/bin/limactl}"
API_URL="${API_URL:-http://127.0.0.1:3000}"
mkdir -p "$BENCH_DIR"

echo "[1/5] Deploying & starting ReflexOS 5-process stack on QNX SDP 8.0..."
"$PROJECT_DIR/scripts/deploy_and_run.sh" > "$BENCH_DIR/qnx800_deploy.out" 2>&1 || true
cat "$BENCH_DIR/qnx800_deploy.out"
rm -f "$BENCH_DIR/qnx800_deploy.out"

sleep 2

echo "[2/5] Capturing raw QNX 8.0 target system info, ELF headers & pidin snapshot..."
"$LIMACTL" shell --workdir "$PROJECT_DIR" qnx-host bash -c '
  echo "=== Cross-Compiled QNX SDP 8.0 ELF Executables ==="
  file build/x86_64/* build/aarch64/*
  echo ""
  echo "=== Live QNX SDP 8.0 Target Inspection ==="
  sshpass -p qnxuser ssh -p 2222 -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null qnxuser@127.0.0.1 "
    uname -a
    echo \"--- pidin info ---\"
    pidin info
    echo \"--- Resource Manager & POSIX Shared Memory Nodes ---\"
    ls -l /dev/surgical_sensor /dev/shmem/reflex_shm
    echo \"--- Live /dev/surgical_sensor POSIX Read ---\"
    cat /dev/surgical_sensor
    echo \"--- QNX Microkernel Process & Thread Priorities (pidin) ---\"
    echo qnxuser | sudo -S pidin | grep -E \"pid|reflex|surgical|storm|telemetry\"
  "
' > "$BENCH_DIR/qnx800_system_info.log"

RAW_JSONL="$BENCH_DIR/qnx800_raw_samples.jsonl"
: > "$RAW_JSONL"

capture_n_frames() {
    local phase_label="$1"
    local count="$2"
    python3 - "$API_URL/api/stream" "$phase_label" "$count" >> "$RAW_JSONL" <<'PY'
import json, sys, urllib.request
url, phase, count = sys.argv[1], sys.argv[2], int(sys.argv[3])
captured = 0
with urllib.request.urlopen(url, timeout=10) as resp:
    for raw in resp:
        line = raw.decode("utf-8", errors="ignore").strip()
        if line.startswith("data: "):
            obj = json.loads(line[6:])
            obj["benchmark_phase"] = phase
            print(json.dumps(obj))
            captured += 1
            if captured >= count:
                break
PY
}

post_cmd() {
    curl -fsS -X POST "$API_URL/api/cmd" -H "Content-Type: application/json" -d "{\"cmd\":\"$1\"}" >/dev/null
}

echo "[3/5] Phase A: Baseline Idle + 1,000x Synchronous MsgSend Benchmark (3 trials)..."
post_cmd "STORM 0"
post_cmd "RESET"
sleep 1
for trial in 1 2 3; do
    post_cmd "BENCH"
    sleep 1
    capture_n_frames "idle_trial_${trial}" 10
done

echo "[4/5] Phase B: 4-Thread CPU Storm + Adversarial Rogue AI Dive + 8.5N Sensor Spike (3 trials)..."
post_cmd "STORM 1"
sleep 2
for trial in 1 2 3; do
    post_cmd "RESET"
    post_cmd "BENCH"
    sleep 1
    post_cmd "AI_ROGUE"
    sleep 2
    capture_n_frames "storm_rogue_trial_${trial}" 10
    post_cmd "RESET"
    sleep 1
    post_cmd "SPIKE 8500"
    sleep 1
    capture_n_frames "storm_spike_trial_${trial}" 10
done
post_cmd "STORM 0"
sleep 1

echo "[5/5] Phase C: Microkernel Process Crash Isolation (_PULSE_CODE_DISCONNECT)..."
"$LIMACTL" shell qnx-host bash -c '
  sshpass -p qnxuser ssh -p 2222 -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null qnxuser@127.0.0.1 \
    "echo qnxuser | sudo -S slay -f ai-surgical-planner || true"
'
sleep 1
capture_n_frames "crash_isolation_slay_ai" 5
"$LIMACTL" shell qnx-host bash -c '
  sshpass -p qnxuser ssh -p 2222 -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null qnxuser@127.0.0.1 \
    "echo qnxuser | sudo -S sh -c \"/data/home/qnxuser/reflex/ai-surgical-planner > /tmp/ai_planner.log 2>&1 </dev/null &\""
'
sleep 1
post_cmd "RESET"
curl -fsS "$API_URL/api/csv" -o "$BENCH_DIR/qnx800_telemetry_export.csv"

echo "=== Raw Benchmark Summary ==="
python3 - "$RAW_JSONL" <<'PY'
import json, statistics, sys
rows = [json.loads(line) for line in open(sys.argv[1]) if line.strip()]
assert all(r.get("live_qnx") is True for r in rows), "Expected 100% live_qnx=True frames!"
for prefix in ["idle_trial", "storm_rogue_trial", "storm_spike_trial", "crash_isolation"]:
    sub = [r for r in rows if r["benchmark_phase"].startswith(prefix)]
    ref_us = [r["reflex_ns"] / 1000.0 for r in sub]
    min_us = min(r["min_reflex_ns"] / 1000.0 for r in sub)
    max_us = max(r["max_reflex_ns"] / 1000.0 for r in sub)
    rtt_us = [r["ipc_rtt_ns"] / 1000.0 for r in sub]
    stall_ms = [r["contended_stall_ns"] / 1e6 for r in sub]
    print(f"{prefix:20s} | n={len(sub):2d} | min_reflex={min_us:6.2f} us | median_reflex={statistics.median(ref_us):7.2f} us | max_window={max_us:9.2f} us | median_ipc_rtt={statistics.median(rtt_us):7.2f} us | median_p9_stall={statistics.median(stall_ms):6.2f} ms | vetoes={max(r['ai_vetoes'] for r in sub)} | crashes={max(r['ai_crashes'] for r in sub)}")
PY
