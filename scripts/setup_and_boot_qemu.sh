#!/usr/bin/env bash
# ReflexOS — Boot Official QNX SDP 8.0 x86_64 QEMU Target (Quickstart Image or mkqnximage)
set -euo pipefail

LIMACTL="${LIMACTL:-$HOME/.local/bin/limactl}"

if [ ! -f "$HOME/.ssh/id_ed25519.pub" ]; then
    mkdir -p "$HOME/.ssh"
    ssh-keygen -t ed25519 -N "" -f "$HOME/.ssh/id_ed25519"
fi
PUBKEY_PATH="$HOME/.ssh/id_ed25519.pub"

INNER_CMD='
    set -e
    QNX_SDP="$HOME/qnx800"
    if [ ! -f "$QNX_SDP/qnxsdp-env.sh" ] && [ -f "'"$HOME"'/qnx800/qnxsdp-env.sh" ]; then
        QNX_SDP="'"$HOME"'/qnx800"
    fi
    source "$QNX_SDP/qnxsdp-env.sh"

    QS_ARCHIVE_DIR="$QNX_SDP/images/qemu"
    if [ -d "$QS_ARCHIVE_DIR" ]; then
        cd "$QS_ARCHIVE_DIR"
        if [ ! -d "$QS_ARCHIVE_DIR/qemu/output" ] && [ -x "./unpack_qemu_image.sh" ]; then
            echo "[ReflexOS] Unpacking official QNX SDP 8.0 QEMU Quickstart image..."
            ./unpack_qemu_image.sh
        fi
        VM_DIR="$QS_ARCHIVE_DIR/qemu"
    else
        VM_DIR="$HOME/qnxvm"
        mkdir -p "$VM_DIR"
        cd "$VM_DIR"
        if [ ! -d "$VM_DIR/output" ]; then
            mkqnximage --type=qemu --arch=x86_64 --ssh-ident="'"$PUBKEY_PATH"'" --noprompt --build
        fi
    fi

    cd "$VM_DIR"
    if [ ! -f "output/ifs.bin" ] || [ ! -f "output/disk-qemu.vmdk" ]; then
        echo "ERROR: Missing output/ifs.bin or output/disk-qemu.vmdk in $VM_DIR"
        ls -la "$VM_DIR/output" || true
        exit 1
    fi

    KVM_ARGS="--cpu max"
    if [ -r /dev/kvm ] && [ -w /dev/kvm ]; then
        KVM_ARGS="--enable-kvm --cpu host"
    fi

    echo "========================================================================"
    echo " Booting QNX SDP 8.0 (x86_64) in QEMU"
    echo "   Directory  : $VM_DIR"
    echo "   SSH Access : ssh -p 2222 root@127.0.0.1 (default password: root)"
    echo "   Telemetry  : tcp://127.0.0.1:7070 -> QNX :7070"
    echo "========================================================================"

    exec qemu-system-x86_64 \
        -smp 2 $KVM_ARGS \
        -m 1536M \
        -drive file=output/disk-qemu.vmdk,if=ide,id=drv0 \
        -netdev user,id=net0,hostfwd=tcp:0.0.0.0:2222-:22,hostfwd=tcp:0.0.0.0:7070-:7070 \
        -device virtio-net-pci,netdev=net0,mac=52:54:00:cf:bf:ed \
        -object rng-random,filename=/dev/urandom,id=rng0 \
        -device virtio-rng-pci,rng=rng0 \
        -kernel output/ifs.bin \
        -serial mon:stdio \
        -nographic
'

if [ "$(uname -s)" = "Linux" ]; then
    exec bash -c "$INNER_CMD"
fi

LIMA_BIN="$(command -v limactl || echo "$LIMACTL")"
exec "$LIMA_BIN" shell qnx-host bash -c "$INNER_CMD"
