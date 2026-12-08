#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -DSYLE_TEST_UMACH_MOCK_MACHINE_BRIDGE -DSYLE_TEST_UMACH_MOCK_VMM -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 -DSYLE_WINDOWS_GUEST -DSYLE_HOST_PARALLEL -DSYLE_FIRMWARE_PERSISTENT \
 -ffunction-sections -fdata-sections -Wl,--gc-sections -I"$tmp" "$here/firmware_memory_owner.c" "$here/../../hvpp/mach/umach.cpp" "$here/../../hvpp/mach/firmware_memory_owner.cpp" "$here/../../hvpp/mach/firmware_start.cpp" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
