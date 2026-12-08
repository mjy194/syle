#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for flags in "" "-DLRTC_FIRMWARE_COLD_BOOT"; do
 python3 "$here/../../tools/host_cc.py" $flags -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 "$here/../../hvpp/vm/vmem/firmware_layout.cpp" "$here/../../hvpp/vm/devices/firmware_cmos_memory.cpp" "$here/../../hvpp/vm/devices/rtc.cpp" "$here/../../hvpp/vm/devices/firmware_cmos.cpp" "$here/../../hvpp/vm/devices/firmware_cmos_access.cpp" "$here/firmware_cmos_valid_write.c" -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -ffreestanding -fno-builtin -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -c "$here/../../hvpp/vm/devices/firmware_cmos_access.cpp" -o "$tmp/model.o"
