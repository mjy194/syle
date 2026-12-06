#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -fsanitize=undefined -I"$tmp" "$here/ioapic_context.c" "$here/../../hvpp/vm/guest_irq_runtime.cpp" "$here/../../hvpp/vm/bus.cpp" "$here/../../hvpp/vm/devices/uart/model.cpp" "$here/../../hvpp/vm/vcpu/events.cpp" "$here/../../hvpp/vm/devices/ioapic.cpp" "$here/../../hvpp/vm/vcpu/lapic.cpp" -o "$tmp/test"
"$tmp/test"
