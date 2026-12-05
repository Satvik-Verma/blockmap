#!/usr/bin/env bash
# Runs the QNX 8.0 QEMU image with no root on the host: user-mode networking, ssh forwarded to
# 127.0.0.1:2222. (QNX's own `mkqnximage --run` wants a bridged network set up with sudo.)
#   tools/vm.sh start | stop | status | ssh [command...] | push <file>... (to /data/home/root)
#   tools/vm.sh view [--port N] [--every S]   the visual view, live from this VM (needs blockmap pushed)
# Defaults live inside this checkout (vm/image, vm/key; tools/quickstart.sh creates them).
# Overrides: VM_DIR (mkqnximage directory), VM_KEY (ssh private key), VM_PORT (default 2222),
# QEMU_ROOT (a QEMU unpacked from distro packages, if qemu-system-x86_64 is not installed).
set -euo pipefail
REPO="$(cd "$(dirname "$0")/.." && pwd)"
VM_DIR="${VM_DIR:-$REPO/vm/image}"
QEMU_ROOT="${QEMU_ROOT:-}"
VM_KEY="${VM_KEY:-$REPO/vm/key}"
PORT="${VM_PORT:-2222}"
PIDFILE="$VM_DIR/qemu.pid"
SSH_OPTS=(-i "$VM_KEY" -p "$PORT" -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR -o ConnectTimeout=5)

running() { [ -f "$PIDFILE" ] && kill -0 "$(cat "$PIDFILE")" 2>/dev/null; }

case "${1:-}" in
start)
    running && { echo "already running (pid $(cat "$PIDFILE"))"; exit 0; }
    [ -f "$VM_DIR/output/ifs.bin" ] || { echo "no QNX image in $VM_DIR; run tools/quickstart.sh first" >&2; exit 1; }
    if command -v qemu-system-x86_64 >/dev/null; then QEMU=qemu-system-x86_64; LIBS=""; DATA=()
    elif [ -z "$QEMU_ROOT" ]; then echo "qemu-system-x86_64 not found; install QEMU (e.g. apt install qemu-system-x86)" >&2; exit 1
    else
        QEMU="$QEMU_ROOT/usr/bin/qemu-system-x86_64"
        LIBS="$QEMU_ROOT/usr/lib/x86_64-linux-gnu:$QEMU_ROOT/lib/x86_64-linux-gnu"
        DATA=(-L "$QEMU_ROOT/usr/share/qemu" -L "$QEMU_ROOT/usr/share/seabios")
    fi
    ACCEL=(-cpu max)                       # plain emulation: QNX 8 does not boot on QEMU's default CPU model
    [ -w /dev/kvm ] && ACCEL=(--enable-kvm --cpu host)
    cd "$VM_DIR"
    LD_LIBRARY_PATH="${LIBS:-${LD_LIBRARY_PATH:-}}" "$QEMU" "${DATA[@]}" -smp 2 "${ACCEL[@]}" -m 1G \
        -drive file=output/disk-qemu,format=raw,if=ide,id=drv0 \
        -netdev "user,id=net0,hostfwd=tcp:127.0.0.1:$PORT-:22" -device virtio-net-pci,netdev=net0,romfile= \
        -object rng-random,filename=/dev/urandom,id=rng0 -device virtio-rng-pci,rng=rng0 \
        -kernel output/ifs.bin -display none -serial "file:$VM_DIR/serial.log" -monitor none \
        -daemonize -pidfile "$PIDFILE"
    echo "started (pid $(cat "$PIDFILE")); waiting for ssh"
    for _ in $(seq 1 90); do
        if ssh "${SSH_OPTS[@]}" root@127.0.0.1 true 2>/dev/null; then echo "ssh is up"; exit 0; fi
        sleep 2
    done
    echo "ssh did not come up; see $VM_DIR/serial.log" >&2; exit 1 ;;
stop)   running && kill "$(cat "$PIDFILE")" && echo stopped || echo "not running"; rm -f "$PIDFILE" ;;
status) running && echo "running (pid $(cat "$PIDFILE"))" || echo "not running" ;;
ssh)    shift; ssh "${SSH_OPTS[@]}" root@127.0.0.1 "$@" ;;
view)   shift
        running || { echo "the VM is not running; start it with tools/vm.sh start" >&2; exit 1; }
        exec python3 "$REPO/tools/blockmap-view.py" --ssh "ssh $(printf "%q " "${SSH_OPTS[@]}")root@127.0.0.1" "$@" ;;
push)   shift; scp -q -i "$VM_KEY" -P "$PORT" -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o LogLevel=ERROR "$@" root@127.0.0.1:/data/home/root/ ;;
*)      echo "usage: vm.sh start|stop|status|ssh [command]|push <files>|view [--port N]" >&2; exit 2 ;;
esac
