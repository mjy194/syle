#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined "$here/../../hvpp/vm/devices/pic/masked.cpp" "$here/../../hvpp/vm/devices/pio_adapters.cpp" "$here/../../hvpp/vm/devices/legacy_isa.cpp" "$here/../../hvpp/vm/devices/pit/channel0.cpp" "$here/../../hvpp/vm/devices/pit/channel2.cpp" "$here/../../hvpp/vm/devices/pic/master.cpp" "$here/../../hvpp/vm/devices/uart/runtime.cpp" "$here/../../hvpp/vm/devices/uart/model.cpp" "$here/firmware_pic_mask.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
