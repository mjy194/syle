#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -DSYLE_WINDOWS_GUEST \
 -fsanitize=undefined -fno-sanitize-recover=undefined \
 "$here/disk_irq_owner.c" "$here/../../hvpp/boot/persistent_runtime.cpp" "$here/../../hvpp/boot/guest_irq_runtime.cpp" "$here/../../hvpp/vm/vcpu/lapic_register.cpp" "$here/../../hvpp/vm/vcpu/events.cpp" "$here/../../hvpp/vm/devices/ioapic.cpp" "$here/../../hvpp/vm/devices/pic/master.c" \
 "$here/../../hvpp/vm/vcpu/guest_apic.cpp" "$here/../../hvpp/vm/vcpu/lapic.cpp" "$here/../../hvpp/vm/vcpu/lapic_timer.cpp" -o "$build/test"
"$build/test"
