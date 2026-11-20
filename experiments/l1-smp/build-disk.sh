#!/bin/sh
# Usage: build-disk.sh bzImage base-root.ext2 gnu-efi-prefix new-output-dir [--nested|--concurrent|--migrate]
set -eu
case "$#:${5:-}" in
    4:|5:--nested|5:--concurrent|5:--migrate) ;;
    *) exit 2 ;;
esac
cpus=${SMP_VCPUS:-2}
case "$cpus" in
    [2-9]|[1-9][0-9]|1[01][0-9]|12[0-8]) ;;
    *) echo 'SMP_VCPUS must be 2 through 128' >&2; exit 2 ;;
esac
if [ "$cpus" != 2 ] && { [ "${5:-}" = --concurrent ] || [ "${5:-}" = --migrate ]; }; then
    echo 'interleave and migration probes require SMP_VCPUS=2' >&2
    exit 2
fi
repo=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
mkdir -- "$4"
out=$(cd -- "$4" && pwd)
flags=
if [ "$#" = 5 ]; then
    flags=-DSMP_NESTED_PROBE
    case "$5" in
        --concurrent) flags="$flags -DSMP_CONCURRENT_PROBE" ;;
        --migrate) flags="$flags -DSMP_MIGRATION_PROBE" ;;
    esac
    cc -static -Os -Wall -Wextra -Werror "$repo/experiments/m4-linux-kvm/l2-probe.c" -o "$out/l2-probe"
fi
if [ "${SMP_SHUTDOWN:-0}" = 1 ]; then
    flags="$flags -DSMP_SHUTDOWN"
fi
sources="$repo/experiments/l1-smp/smp-init.c"
if [ "${SMP_LATENCY:-0}" = 1 ]; then
    flags="$flags -DSMP_LATENCY -pthread"
    if [ "${SMP_LATENCY_TRACE:-0}" = 1 ]; then
        flags="$flags -DSMP_LATENCY_TRACE"
    fi
    if [ "${SMP_TSC_WATCH:-0}" = 1 ]; then
        flags="$flags -DSMP_TSC_WATCH"
    fi
    if [ "${SMP_LATENCY_FRESH:-0}" = 1 ]; then
        flags="$flags -DSMP_LATENCY_FRESH"
    fi
    musl-gcc $flags -DSMP_VCPUS="$cpus" -static -Wall -Wextra -Werror -Os "$sources" \
        "$repo/experiments/l1-smp/smp-latency.c" -o "$out/smp-init"
else
    musl-gcc $flags -DSMP_VCPUS="$cpus" -static -Wall -Wextra -Werror -Os "$sources" -o "$out/smp-init"
fi
cp -- "$2" "$out/root.ext2"
(cd "$out" && debugfs -w -R 'write smp-init /sbin/smp-init' root.ext2 &&
 debugfs -R 'dump /sbin/smp-init verify-init' root.ext2 && cmp smp-init verify-init)
if [ "$#" = 5 ]; then
    (cd "$out" && debugfs -w -R 'write l2-probe /sbin/smp-l2-probe' root.ext2 &&
     debugfs -R 'dump /sbin/smp-l2-probe verify-l2' root.ext2 && cmp l2-probe verify-l2)
fi
efi_flags='-DSYLE_DISK_LINUX -DSYLE_DISK_ROOT -DSYLE_DISK_SMP_PROBE'
if [ "${SMP_SHUTDOWN:-0}" = 1 ]; then
    efi_flags="$efi_flags -DSYLE_DISK_SMP_NO_EFI_RUNTIME"
fi
UEFI_DISK_CFLAGS="$efi_flags" \
    sh "$repo/guest/uefi-disk/build.sh" "$out/efi" "$3"
python3 "$repo/guest/uefi-disk/make-disk.py" --efi "$out/efi/BOOTX64.EFI" \
    --linux "$1" --rootfs "$out/root.ext2" --output "$out/seed.img"
