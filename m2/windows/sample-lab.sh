#!/usr/bin/env bash
set -euo pipefail
umask 077
disk=${SYLE_WIN11_DISK:-"$HOME/vms/syle-persistent/w11-saved.qcow2"}
repo=$(cd "$(dirname "$0")/../.." && pwd)
firmware="$repo/efi/build/win11-queue-recheck"
case "${1:-}" in
  '') keep=false ;;
  --keep) keep=true ;;
  *) echo 'Usage: sample-lab.sh [--keep]' >&2; exit 2 ;;
esac
[[ $# -le 1 && -r "$disk" && -r "$firmware/code.fd" && -r "$firmware/vars.fd" ]] || {
  echo 'Check the Windows disk and the reference OVMF files.' >&2; exit 2;
}
disk=$(realpath "$disk")
run=$(mktemp -d "$repo/efi/build/sample-lab-XXXXXX")
cp "$firmware/vars.fd" "$run/vars.fd"
printf 'Run directory: %s\n' "$run"
cd "$run"
if "$keep"; then
  qemu-img create -q -f qcow2 -F qcow2 -b "$disk" evidence.qcow2
  drive="file=evidence.qcow2"
else
  drive="snapshot=on,file=${disk//,/,,}"
fi
exec qemu-system-x86_64 -name win11-sample-lab -machine q35,accel=kvm \
  -cpu host -smp 4,sockets=1,cores=4,threads=1 -m 4096M -nic none \
  -drive "if=pflash,format=raw,readonly=on,file=$firmware/code.fd" \
  -drive if=pflash,format=raw,file=vars.fd \
  -drive "if=none,id=win,format=qcow2,${drive}" \
  -device virtio-blk-pci,drive=win,disable-modern=on,bootindex=1 \
  -vga std -display "${SYLE_LAB_DISPLAY:-gtk}" -monitor none -serial none \
  -no-reboot -qmp unix:qmp.sock,server=on,wait=off
