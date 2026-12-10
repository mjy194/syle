#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined "$here/../../hvpp/vm/vcpu/cpu_model.cpp" "$here/firmware_cpu_profile.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
