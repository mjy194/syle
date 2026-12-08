#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined -DFFC_RAMFB -DFFC_NO_KERNEL_BLOBS "$here/../../hvpp/vm/devices/acpi_tables.cpp" "$here/firmware_ramfb.c" "$here/../../hvpp/vm/devices/firmware_ramfb.cpp" "$here/../../hvpp/vm/devices/ramfb_config.cpp" "$here/../../hvpp/vm/devices/firmware_fwcfg.cpp" -o "$build/test"
ASAN_OPTIONS=detect_leaks=0 "$build/test"
