#!/bin/sh
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 "$syle_test_root/tools/host_cc.py" -std=c11 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -fsanitize=undefined \
    -fno-sanitize-recover=undefined -I"$build" \
    "$here/runtime_priority.c" "$here/../../hvpp/vm/guest_irq_runtime.cpp" "$here/../../hvpp/vm/bus.cpp" "$here/../../hvpp/vm/devices/uart/model.cpp" "$here/../../hvpp/vm/devices/ioapic.cpp" "$here/../../hvpp/vm/vcpu/events.cpp" \
    "$here/../../hvpp/vm/vcpu/lapic.cpp" -o "$build/test"
"$build/test"
