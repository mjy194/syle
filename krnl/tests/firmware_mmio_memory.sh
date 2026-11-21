#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 "$here/../firmware_layout.c" "$here/../firmware_memory.c" "$here/../firmware_mmio_memory.c" "$here/../guest_mmio_mov.c" "$here/firmware_mmio_memory.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -ffreestanding -fno-builtin \
 -c "$here/../firmware_mmio_memory.c" -o "$tmp/memory.o"

${CC:-cc} -DSYLE_M2_WINDOWS -DSYLE_FIRMWARE_BOOT_LINUX -I"$here/.." -std=c11 -Wall -Wextra -Werror -Wno-missing-field-initializers -O2 \
 "$here/../firmware_layout.c" "$here/../firmware_memory.c" "$here/../../m2/platform/krnl/firmware_mmio_memory.c" "$here/../guest_mmio_mov.c" "$here/firmware_mmio_memory.c" -o "$tmp/windows"
"$tmp/windows"
