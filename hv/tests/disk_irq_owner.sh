#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -DSYLE_WINDOWS_GUEST \
 -fsanitize=undefined -fno-sanitize-recover=undefined \
 "$here/disk_irq_owner.c" "$here/../../hvpp/vm/persistent_runtime.cpp" "$here/../../hvpp/vm/guest_irq_runtime.cpp" "$here/../../hvpp/vm/bus.cpp" "$here/../../hvpp/vm/devices/uart/model.cpp" "$here/../../hvpp/vm/vcpu/events.cpp" "$here/../../hvpp/vm/devices/ioapic.cpp" "$here/../../hvpp/vm/devices/pic/master.cpp" \
 "$here/../../hvpp/vm/vcpu/lapic.cpp" -o "$build/test"
"$build/test"
