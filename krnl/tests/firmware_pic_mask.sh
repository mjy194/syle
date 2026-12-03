#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined "$here/../../hv/devices/pic/masked.c" "$here/../../hvpp/vm/devices/pio_adapters.cpp" "$here/../../hv/platform/legacy_isa.c" "$here/../../hv/devices/pit/channel0.c" "$here/../../hv/devices/pit/channel2.c" "$here/../../hv/devices/pic/master.c" "$here/../../hv/devices/uart/runtime.c" "$here/../../hv/devices/uart/model.c" "$here/firmware_pic_mask.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
