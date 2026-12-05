#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
vm="$here/../../hvpp/vm"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -ffunction-sections -fdata-sections -Wl,--gc-sections \
    "$here/instruction_exits.cpp" "$vm/bsp_exits.cpp" "$vm/ap_runtime.cpp" "$vm/vcpu/instructions.cpp" \
    "$vm/vcpu/ext/debug.cpp" "$vm/vcpu/ext/pmu.cpp" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"

c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined "$vm/vcpu/ext/pmu.cpp" "$here/pmu_retirement.cpp" -o "$tmp/pmu"
ASAN_OPTIONS=detect_leaks=0 "$tmp/pmu"
