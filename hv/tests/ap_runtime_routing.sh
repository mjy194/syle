#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
vm="$here/../../hvpp/vm"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections -fsanitize=undefined -fno-sanitize-recover=all \
    -c "$vm/irq/vtimer.cpp" -o "$tmp/vtimer.o"
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all \
    -DSYLE_AP_NATIVE_ENTRY -DSYLE_AP_FIXED_GROUP -DSYLE_NESTED_VMX \
    -ffunction-sections -fdata-sections -Wl,--gc-sections \
    "$here/ap_runtime_routing.cpp" "$vm/ap_runtime.cpp" "$vm/vcpu/lapic.cpp" "$tmp/vtimer.o" -o "$tmp/test"
"$tmp/test"
