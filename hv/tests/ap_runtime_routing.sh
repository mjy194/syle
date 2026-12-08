#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
vm="$here/../../hvpp/vm"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for c in firmware_timer_100m_mmio firmware_timer_100m; do
    ${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -ffunction-sections -fdata-sections -fsanitize=undefined -fno-sanitize-recover=all \
        -c "$vm/irq/$c.cpp" -o "$tmp/$c.o"
done
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all \
    -DSYLE_AP_NATIVE_ENTRY -DSYLE_AP_FIXED_GROUP -DSYLE_NESTED_VMX \
    -ffunction-sections -fdata-sections -Wl,--gc-sections \
    "$here/ap_runtime_routing.cpp" "$vm/ap_runtime.cpp" "$vm/vcpu/lapic.cpp" "$tmp/firmware_timer_100m_mmio.o" "$tmp/firmware_timer_100m.o" -o "$tmp/test"
"$tmp/test"
