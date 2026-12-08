#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$root/tools/host_cc.py" -std=c11 -DSYLE_TEST_VM_MOCK_CTX -Wall -Wextra -Werror -O1 -g \
 -ffunction-sections -fdata-sections -Wl,--gc-sections -fsanitize=address,undefined -fno-sanitize-recover=all \
 "$root/hvpp/tests/device_exit_context.cpp" "$root/hvpp/vm/devices/exit_context.cpp" \
 "$root/hvpp/vm/bus.cpp" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
