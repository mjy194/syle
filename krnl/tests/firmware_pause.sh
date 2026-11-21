#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -DSYLE_FMM_DE_CONFIG \
 "$here/../firmware_layout.c" "$here/../firmware_memory.c" "$here/../firmware_mmio_memory.c" \
 "$here/../firmware_pause.c" "$here/firmware_pause.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -ffreestanding -fno-builtin \
 -c "$here/../firmware_pause.c" -o "$tmp/pause.o"

platform="$here/../../m2/platform/krnl"
# Use the Windows platform overlay's page walker and memory descriptor.
${CC:-cc} -std=c11 -Wall -Wextra -Werror -O2 -D_POSIX_C_SOURCE=200112L -DSYLE_M2_WINDOWS \
 -DSYLE_FIRMWARE_BOOT_LINUX -DSYLE_FMM_DE_CONFIG -I"$here/.." \
 -include "$platform/firmware_mmio_memory.h" "$here/../firmware_layout.c" \
 "$here/../firmware_memory.c" "$platform/firmware_mmio_memory.c" \
 "$here/../firmware_pause.c" "$here/firmware_pause.c" -o "$tmp/windows"
"$tmp/windows"
