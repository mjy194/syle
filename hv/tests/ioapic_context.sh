#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -I"$tmp" "$here/ioapic_context.c" "$here/../../hvpp/boot/guest_irq_runtime.cpp" "$here/../../hvpp/vm/vcpu/lapic_register.cpp" "$here/../../hvpp/vm/vcpu/events.cpp" "$here/../../hvpp/vm/devices/ioapic.cpp" "$here/../../hvpp/vm/vcpu/guest_apic.cpp" "$here/../../hvpp/vm/vcpu/lapic.cpp" "$here/../../hvpp/vm/vcpu/lapic_timer.cpp" -o "$tmp/test"
"$tmp/test"
