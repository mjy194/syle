#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -ffunction-sections -Wl,--gc-sections -Wall -Wextra -Werror -fsanitize=address,undefined "$here/ap_cpu_exits.c" "$here/../mach_profile.c" "$here/../../hvpp/vm/ap_runtime.cpp" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
