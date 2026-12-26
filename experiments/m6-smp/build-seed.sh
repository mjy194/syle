#!/bin/sh
# Emit only the new seed path on stdout. The input disk is never opened writable.
set -eu
repo=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
base=${1:-$repo/efi/build/nest16-fixture/seed.img}
test "$(wc -c < "$base")" -eq 67108864
out=$(mktemp -d /tmp/syle-m6-seed.XXXXXXXX)
export TMPDIR="$out"
cp -- "$base" "$out/seed.img"
cd "$out"
# guest/uefi-disk/make-disk.py puts the ext2 partition at LBA 75776.
python3 - <<'PY'
import struct
with open('seed.img', 'rb') as disk:
    disk.seek(512)
    if disk.read(8) != b'EFI PART':
        raise SystemExit('expected GPT')
    disk.seek(2 * 512 + 128 + 32)
    if struct.unpack('<QQ', disk.read(16)) != (75776, 131038):
        raise SystemExit('unexpected root partition')
PY
dd if=seed.img of=root.ext2 bs=512 skip=75776 count=55263 status=none
cc -static -Os -Wall -Wextra -Werror "$repo/experiments/m4-linux-kvm/l2-probe.c" -o l2-probe
cat >smp-init <<'INIT'
#!/bin/sh
export PATH=/bin:/sbin
mount -t proc proc /proc || exec /bin/sh
mount -t sysfs sysfs /sys || exec /bin/sh
mount -t devtmpfs devtmpfs /dev 2>/dev/null
mount -t ext2 -o remount,rw /dev/vda2 / || exec /bin/sh
echo SYLE_DISK_ROOT_READY
cat /proc/mounts
printf 'SMP_ONLINE=%s\n' "$(cat /sys/devices/system/cpu/online)"
/bin/l2-probe --long-mode 2>&1
printf 'KVM_PROBE_DONE rc=%d\n' "$?"
while :; do setsid cttyhack /bin/sh -i; done
INIT
chmod 755 smp-init l2-probe
debugfs -w -R 'rm /sbin/smp-init' root.ext2 >&2
for dest in /sbin/smp-init /bin/l2-probe; do
    src=${dest##*/}
    debugfs -w -R "write $src $dest" root.ext2 >&2
    debugfs -R "dump $dest verify-$src" root.ext2 >&2
    cmp "$src" "verify-$src"
done
e2fsck -fn root.ext2 >&2
dd if=root.ext2 of=seed.img bs=512 seek=75776 conv=notrunc status=none
printf '%s/seed.img\n' "$out"
