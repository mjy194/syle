#!/bin/sh
# Host-only device-model checks. Does not launch a guest or invoke QEMU.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
for test in lapic_timer guest_timer; do
    python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
        "$root/hvpp/vm/vcpu/lapic_timer.cpp" "$root/krnl/tests/$test.c" -o "$build/$test"
    "$build/$test"
done
for test in ioapic guest_ioapic; do
    python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
        "$root/hvpp/vm/devices/ioapic.cpp" "$root/hv/device_bus.c" \
        "$root/krnl/tests/$test.c" -o "$build/$test"
    "$build/$test"
done
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
    "$root/hvpp/vm/vcpu/lapic.cpp" "$root/hvpp/vm/devices/ioapic.cpp" \
    "$root/krnl/tests/lapic_external.c" -o "$build/lapic_external"
"$build/lapic_external"
for unit in lapic_timer lapic; do
    ${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -ffreestanding -mno-red-zone \
        -c "$root/hvpp/vm/vcpu/$unit.cpp" -o "$build/$unit.o"
done
 ${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -ffreestanding -fno-exceptions -fno-rtti -mno-red-zone \
    -c "$root/hvpp/vm/devices/ioapic.cpp" -o "$build/ioapic.o"
