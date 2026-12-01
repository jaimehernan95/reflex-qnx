#!/usr/bin/env bash
# ReflexOS — Cross-Compile QNX SDP 8.0 Binaries (Native Linux, macOS Lima VM, or Docker)
set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
ARCH="${1:-x86_64}"
LIMACTL="${LIMACTL:-$HOME/.local/bin/limactl}"

# 1) macOS host via lightweight Apple Virtualization.framework Lima VM (qnx-host)
if [ "$(uname -s)" = "Darwin" ] && { [ -x "$LIMACTL" ] || command -v limactl >/dev/null 2>&1; }; then
    LIMA_BIN="$(command -v limactl || echo "$LIMACTL")"
    echo "[ReflexOS] Cross-compiling 5 processes for QNX 8.0 ($ARCH) via Ubuntu 22.04 VM..."
    exec "$LIMA_BIN" shell --workdir "$PROJECT_DIR" qnx-host bash -c "
        set -e
        if [ -f \"\$HOME/qnx800/qnxsdp-env.sh\" ]; then
            source \"\$HOME/qnx800/qnxsdp-env.sh\"
        elif [ -f '$HOME/qnx800/qnxsdp-env.sh' ]; then
            export HOME='$HOME'
            source '$HOME/qnx800/qnxsdp-env.sh'
        else
            echo 'ERROR: qnxsdp-env.sh not found! Run ./scripts/install_qnx800_cli.sh first.'
            exit 1
        fi
        cd '$PROJECT_DIR'
        rm -rf build/'$ARCH' && make ARCH='$ARCH'
        echo ''
        echo '=== Verified QNX SDP 8.0 ELF Executables ==='
        file build/'$ARCH'/*
    "
fi

# 2) Native Linux host
QNX_SDP_DIR="${QNX_SDP_DIR:-$HOME/qnx800}"
if [ "$(uname -s)" = "Linux" ]; then
    source "$QNX_SDP_DIR/qnxsdp-env.sh"
    cd "$PROJECT_DIR"
    make clean && make ARCH="$ARCH"
    file "build/$ARCH/"*
    exit 0
fi

echo "ERROR: Could not locate QNX build environment."
exit 1
