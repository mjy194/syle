#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 "$here/../../hv/firmware_layout.c" "$here/../../hv/firmware_memory.c" "$here/../../hv/firmware_mmio_memory.c" "$here/../../hv/guest_mmio_mov.c" "$here/firmware_mmio_memory.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -ffreestanding -fno-builtin \
 -c "$here/../../hv/firmware_mmio_memory.c" -o "$tmp/memory.o"

for ram_flags in "" "-DSYLE_WINDOWS_RAM_4G"; do
${CC:-cc} $ram_flags -DSYLE_M2_WINDOWS -DSYLE_FIRMWARE_BOOT_LINUX -I"$here/.." -std=c11 -Wall -Wextra -Werror -Wno-missing-field-initializers -O2 -fsanitize=undefined -fno-sanitize-recover=undefined \
 "$here/../../hv/firmware_layout.c" "$here/../../hv/firmware_memory.c" "$here/../../hv/firmware_mmio_memory.c" "$here/../../hv/guest_mmio_mov.c" "$here/firmware_mmio_memory.c" -o "$tmp/windows"
"$tmp/windows"
done
