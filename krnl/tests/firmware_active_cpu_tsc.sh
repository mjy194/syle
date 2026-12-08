#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 "$here/../../hvpp/vm/vcpu/firmware_cpu_profile.cpp" "$here/../../hvpp/vm/vcpu/firmware_active_cpu.cpp" "$here/../../hvpp/vm/vcpu/firmware_active_cpu_de.cpp" "$here/../../hvpp/vm/vcpu/firmware_active_cpu_tsc.cpp" "$here/firmware_active_cpu_tsc.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
