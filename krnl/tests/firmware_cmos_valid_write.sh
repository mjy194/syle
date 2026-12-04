#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for flags in "" "-DLRTC_FIRMWARE_COLD_BOOT"; do
 ${CC:-cc} $flags -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 "$here/../../hv/firmware_layout.c" "$here/../../hv/firmware_cmos_memory.c" "$here/../../hv/linux_rtc.c" "$here/../../hv/firmware_cmos.c" "$here/../../hvpp/vm/devices/firmware_cmos_access.c" "$here/firmware_cmos_valid_write.c" -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
${CC:-cc} -std=c11 -Wall -Wextra -Werror -ffreestanding -fno-builtin -c "$here/../../hvpp/vm/devices/firmware_cmos_access.c" -o "$tmp/model.o"
