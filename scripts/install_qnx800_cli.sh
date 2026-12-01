#!/usr/bin/env bash
# ReflexOS — One-Step QNX SDP 8.0 Headless Installer for macOS (via Ubuntu Lima VM)
# Syncs your myQNX Everywhere license & installs QNX SDP 8.0 + QEMU packages cleanly.
set -euo pipefail

LIMACTL="${LIMACTL:-$HOME/.local/bin/limactl}"
MYQNX_USER="${MYQNX_USER:-jaime.hernan96@gmail.com}"

echo "======================================================================"
echo " QNX Software Center 2.0.4 — macOS Headless Setup (via Ubuntu x86_64)"
echo " Account : $MYQNX_USER"
echo "======================================================================"

if [ -z "${MYQNX_PASSWORD:-}" ]; then
    read -rsp "Enter your myQNX password for $MYQNX_USER (hidden): " MYQNX_PASSWORD
    echo ""
fi

"$LIMACTL" shell qnx-host env MYQNX_USER="$MYQNX_USER" MYQNX_PASSWORD="$MYQNX_PASSWORD" bash -c '
    set -euo pipefail
    cd "$HOME"
    QSC="$HOME/qnx/qnxsoftwarecenter/qnxsoftwarecenter_clt"
    DEST="$HOME/qnx800"

    echo "[1/4] Syncing & activating your deployed QNX Everywhere 8.0 license..."
    "$QSC" -myqnx.user "$MYQNX_USER" -myqnx.password "$MYQNX_PASSWORD" \
        -syncLicenseKeys -activateAll -listLicenseKeys -vmargs -Xmx1536m

    echo "[2/4] Discovering QNX SDP 8.0 baseline package ID..."
    ACCESSIBLE="$("$QSC" -myqnx.user "$MYQNX_USER" -myqnx.password "$MYQNX_PASSWORD" \
        -mirror -listAccessible -vmargs -Xmx1536m)"

    echo "$ACCESSIBLE" | grep -iE "qnx800|sdp.*8\.0|qemu|virt" | head -n 30 || true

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

    echo "[4/4] Ensuring QEMU / mkqnximage virtualization target packages are installed..."
    EXTRA_PKGS=$(echo "$ACCESSIBLE" | awk "/com\.qnx\.qnx800\.(target\.virt|quickstart|host)/ {print \$1}" | sed "s|/.*||" | sort -u | paste -sd "," - || true)
    if [ -n "$EXTRA_PKGS" ]; then
        echo "Installing additional target/virt packages: $EXTRA_PKGS"
        "$QSC" -myqnx.user "$MYQNX_USER" -myqnx.password "$MYQNX_PASSWORD" \
            -destination "$DEST" -installPackage "$EXTRA_PKGS" -vmargs -Xmx1536m || true
    fi

    echo "======================================================================"
    echo " SUCCESS! QNX SDP 8.0 Installed at $DEST"
    ls -la "$DEST"
    source "$DEST/qnxsdp-env.sh"
    qcc -V
    echo "======================================================================"
'
