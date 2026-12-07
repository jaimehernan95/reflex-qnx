#!/usr/bin/env bash
# ReflexOS — Headless QNX SDP 8.0 Installer Helper (via Linux Host / Lima VM)
# Syncs an active myQNX Everywhere license & installs QNX SDP 8.0 + QEMU packages.
set -euo pipefail

LIMACTL="${LIMACTL:-$HOME/.local/bin/limactl}"

echo "======================================================================"
echo " QNX Software Center 2.0.4 — Headless Setup Helper"
echo "======================================================================"

if [ -z "${MYQNX_USER:-}" ]; then
    read -rp "Enter your myQNX email address: " MYQNX_USER
fi

if [ -z "${MYQNX_PASSWORD:-}" ]; then
    read -rsp "Enter your myQNX password for $MYQNX_USER (hidden): " MYQNX_PASSWORD
    echo ""
fi

RUN_INSTALL='
    set -euo pipefail
    cd "$HOME"
    QSC="${QSC_BIN:-$HOME/qnx/qnxsoftwarecenter/qnxsoftwarecenter_clt}"
    DEST="${QNX_SDP_DIR:-$HOME/qnx800}"

    echo "[1/4] Syncing & activating deployed QNX Everywhere 8.0 license..."
    "$QSC" -myqnx.user "$MYQNX_USER" -myqnx.password "$MYQNX_PASSWORD" \
        -syncLicenseKeys -activateAll -listLicenseKeys -vmargs -Xmx1536m

    echo "[2/4] Discovering QNX SDP 8.0 baseline package ID..."
    ACCESSIBLE="$("$QSC" -myqnx.user "$MYQNX_USER" -myqnx.password "$MYQNX_PASSWORD" \
        -mirror -listAccessible -vmargs -Xmx1536m)"

    BASELINE_ID="com.qnx.qnx800"
    if ! echo "$ACCESSIBLE" | grep -q "com.qnx.qnx800"; then
        DETECTED=$(echo "$ACCESSIBLE" | awk "/sdp/ && /8\.0/ {print \$1; exit}")
        if [ -n "$DETECTED" ]; then
            BASELINE_ID="$DETECTED"
        fi
    fi

    echo "[3/4] Installing QNX SDP 8.0 baseline ($BASELINE_ID) into $DEST..."
    "$QSC" -myqnx.user "$MYQNX_USER" -myqnx.password "$MYQNX_PASSWORD" \
        -destination "$DEST" -installBaseline "$BASELINE_ID" -vmargs -Xmx1536m

    echo "[4/4] Ensuring QEMU / virtualization target packages are installed..."
    EXTRA_PKGS=$(echo "$ACCESSIBLE" | awk "/com\.qnx\.qnx800\.(target\.virt|quickstart|host)/ {print \$1}" | sed "s|/.*||" | sort -u | paste -sd "," - || true)
    if [ -n "$EXTRA_PKGS" ]; then
        "$QSC" -myqnx.user "$MYQNX_USER" -myqnx.password "$MYQNX_PASSWORD" \
            -destination "$DEST" -installPackage "$EXTRA_PKGS" -vmargs -Xmx1536m || true
    fi

    echo "======================================================================"
    echo " QNX SDP 8.0 Installed at $DEST"
    source "$DEST/qnxsdp-env.sh"
    qcc -V
    echo "======================================================================"
'

if [ "$(uname -s)" = "Linux" ]; then
    MYQNX_USER="$MYQNX_USER" MYQNX_PASSWORD="$MYQNX_PASSWORD" bash -c "$RUN_INSTALL"
else
    "$LIMACTL" shell qnx-host env MYQNX_USER="$MYQNX_USER" MYQNX_PASSWORD="$MYQNX_PASSWORD" bash -c "$RUN_INSTALL"
fi
