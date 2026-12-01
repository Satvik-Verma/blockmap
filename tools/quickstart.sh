#!/usr/bin/env bash
# From a fresh checkout to blockmap's reports on QNX 8.0 in QEMU, in one command. No root.
#   source ~/qnx800/qnxsdp-env.sh      (your QNX SDP 8.0 environment)
#   tools/quickstart.sh
# It builds blockmap and the demos, makes an ssh key and a QEMU image under vm/ (first run
# only, about a minute), boots it, and runs every demo. Stop the VM with: tools/vm.sh stop
set -euo pipefail
cd "$(dirname "$0")/.."
[ -n "${QNX_HOST:-}" ] && command -v qcc >/dev/null || { echo "QNX SDP 8.0 environment not loaded. Run: source ~/qnx800/qnxsdp-env.sh" >&2; exit 1; }
command -v qemu-system-x86_64 >/dev/null || [ -n "${QEMU_ROOT:-}" ] || { echo "qemu-system-x86_64 not found. Install QEMU (Debian/Ubuntu: sudo apt install qemu-system-x86)." >&2; exit 1; }

echo "== 1/4 building blockmap and the demo programs for QNX (x86_64)"
make -s qnx qnx-demos

echo "== 2/4 QNX 8.0 QEMU image"
mkdir -p vm/image
[ -f vm/key ] || ssh-keygen -q -t ed25519 -N '' -C blockmap-demo-vm -f vm/key
if [ ! -f vm/image/output/ifs.bin ]; then
    ( cd vm/image && mkqnximage --type=qemu --arch=x86_64 --ssh-ident="$PWD/../key.pub" --secure-procfs=no --hostname=blockmap --noprompt >/dev/null )
fi

echo "== 3/4 booting (user-mode networking, ssh on 127.0.0.1:${VM_PORT:-2222})"
tools/vm.sh start

echo "== 4/4 running the demos"
tools/demo.sh system deadlock mutex inversion inherit bottleneck stress
echo
echo "Done. The VM is still running: 'tools/vm.sh ssh' for a shell, 'tools/vm.sh stop' to stop it."
