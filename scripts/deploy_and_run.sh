#!/usr/bin/env bash
# ReflexOS — Deploy All 5 Cross-Compiled Binaries to Running QNX 8.0 QEMU VM & Launch
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
LIMACTL="${LIMACTL:-$HOME/.local/bin/limactl}"
QNX_USER="${QNX_SSH_USER:-qnxuser}"
QNX_PASS="${QNX_SSH_PASS:-qnxuser}"

if [ ! -f "$PROJECT_DIR/build/x86_64/reflex-safety-core" ]; then
    "$PROJECT_DIR/scripts/qnx_docker_build.sh" x86_64
fi

run_deploy() {
    local ssh_opts=(-o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o ConnectTimeout=10)
    echo "[ReflexOS] Stopping any running ReflexOS processes on QNX 8.0..."
    sshpass -p "$QNX_PASS" ssh -p 2222 "${ssh_opts[@]}" "$QNX_USER@127.0.0.1" \
        "echo '$QNX_PASS' | sudo -S slay -f telemetry-bridge cpu-storm-hog ai-surgical-planner dev-surgical-sensor reflex-safety-core 2>/dev/null || true; mkdir -p /data/home/$QNX_USER/reflex"

    echo "[ReflexOS] Uploading 5 QNX 8.0 ELF binaries & startup script..."
    sshpass -p "$QNX_PASS" scp -P 2222 "${ssh_opts[@]}" \
        "$PROJECT_DIR/build/x86_64/reflex-safety-core" \
        "$PROJECT_DIR/build/x86_64/dev-surgical-sensor" \
        "$PROJECT_DIR/build/x86_64/ai-surgical-planner" \
        "$PROJECT_DIR/build/x86_64/cpu-storm-hog" \
        "$PROJECT_DIR/build/x86_64/telemetry-bridge" \
        "$PROJECT_DIR/qnx_config/start_reflex_target.sh" \
        "$QNX_USER@127.0.0.1:/data/home/$QNX_USER/reflex/"

    echo "[ReflexOS] Launching 5-process QNX 8.0 Simplex stack..."
    sshpass -p "$QNX_PASS" ssh -p 2222 "${ssh_opts[@]}" "$QNX_USER@127.0.0.1" \
        "chmod +x /data/home/$QNX_USER/reflex/* && echo '$QNX_PASS' | sudo -S /data/home/$QNX_USER/reflex/start_reflex_target.sh"
}

if [ "$(uname -s)" = "Linux" ]; then
    run_deploy
    exit 0
fi

LIMA_BIN="$(command -v limactl || echo "$LIMACTL")"
export PROJECT_DIR QNX_USER QNX_PASS
"$LIMA_BIN" shell qnx-host bash -c "
    set -e
    SSH_OPTS=(-o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o ConnectTimeout=10)
    echo '[ReflexOS] Stopping any running ReflexOS processes on QNX 8.0...'
    sshpass -p '$QNX_PASS' ssh -p 2222 \"\${SSH_OPTS[@]}\" '$QNX_USER@127.0.0.1' \
        \"echo '$QNX_PASS' | sudo -S slay -f telemetry-bridge cpu-storm-hog ai-surgical-planner dev-surgical-sensor reflex-safety-core 2>/dev/null || true; mkdir -p /data/home/$QNX_USER/reflex\"

    echo '[ReflexOS] Uploading 5 QNX 8.0 ELF binaries & startup script...'
    sshpass -p '$QNX_PASS' scp -P 2222 \"\${SSH_OPTS[@]}\" \
        '$PROJECT_DIR/build/x86_64/reflex-safety-core' \
        '$PROJECT_DIR/build/x86_64/dev-surgical-sensor' \
        '$PROJECT_DIR/build/x86_64/ai-surgical-planner' \
        '$PROJECT_DIR/build/x86_64/cpu-storm-hog' \
        '$PROJECT_DIR/build/x86_64/telemetry-bridge' \
        '$PROJECT_DIR/qnx_config/start_reflex_target.sh' \
        '$QNX_USER@127.0.0.1:/data/home/$QNX_USER/reflex/'

    echo '[ReflexOS] Launching 5-process QNX 8.0 Simplex stack...'
    sshpass -p '$QNX_PASS' ssh -p 2222 \"\${SSH_OPTS[@]}\" '$QNX_USER@127.0.0.1' \
        \"chmod +x /data/home/$QNX_USER/reflex/* && echo '$QNX_PASS' | sudo -S /data/home/$QNX_USER/reflex/start_reflex_target.sh\"
"
