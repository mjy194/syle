#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

CXX=${CXX:-g++}
CXXFLAGS="-std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined"
INCS="-I$root/include -I$root/hv -I$root/hvpp"
export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0}

# 1. bus + fw_devs + dev_ops three-state io_status contracts
$CXX $CXXFLAGS $INCS \
    "$root/hvpp/tests/dev_bus.cpp" \
    "$root/hvpp/vm/bus.cpp" \
    "$root/hvpp/vm/devices/fw_devs.cpp" \
    "$root/hvpp/vm/devices/pt_device.cpp" \
    "$root/hvpp/vm/devices/pci_pt_mapping.cpp" \
    "$root/hvpp/vm/devices/acpi_tables.cpp" \
    -o "$tmp/dev_bus"
"$tmp/dev_bus"

# 2. pio_retire two-phase byte helper contracts
$CXX $CXXFLAGS $INCS \
    "$root/hvpp/tests/pio_retire.cpp" \
    -o "$tmp/pio_retire"
"$tmp/pio_retire"

# 3. vcpu normal I/O behavior (scalar/string PIO, MMIO pre-validation, staged PIO, zero-count REP)
$CXX $CXXFLAGS $INCS \
    "$root/hvpp/tests/vcpu_io_normal.cpp" \
    "$root/hvpp/vm/vcpu/vcpu.cpp" \
    "$root/hvpp/vm/vcpu/events.cpp" \
    "$root/hvpp/vm/bus.cpp" \
    "$root/hvpp/vm/vmem/vmem.cpp" \
    "$root/hvpp/vm/vmem/guest_access.cpp" \
    "$root/hvpp/vm/irq/virq.cpp" \
    "$root/hvpp/vm/irq/vlapic.cpp" \
    "$root/hvpp/vm/irq/vtimer.cpp" \
    "$root/hvpp/vm/vclock.cpp" \
    "$root/hvpp/vm/devices/fw_devs.cpp" \
    "$root/hvpp/vm/devices/pt_device.cpp" \
    "$root/hvpp/vm/devices/pci_pt_mapping.cpp" \
    "$root/hvpp/vm/devices/acpi_tables.cpp" \
    "$root/hvpp/hv/hv.cpp" \
    "$root/hvpp/hv/hvmem.cpp" \
    "$root/hvpp/hv/hvdev.cpp" \
    "$root/hvpp/hv/native/pci_pt_hw.cpp" \
    -o "$tmp/vcpu_io_normal"
"$tmp/vcpu_io_normal"

# 4. Migrated UART/PIC/ISA-domain two-phase PIO device contracts
$CXX $CXXFLAGS $INCS \
    "$root/hvpp/tests/vm_pio_devices.cpp" \
    "$root/hvpp/vm/bus.cpp" \
    "$root/hvpp/vm/devices/legacy_isa.cpp" \
    "$root/hvpp/vm/devices/pit/channel0.cpp" \
    "$root/hvpp/vm/devices/pic/master.cpp" \
    "$root/hvpp/vm/devices/pic/masked.cpp" \
    "$root/hvpp/vm/devices/uart/model.cpp" \
    "$root/hvpp/vm/devices/uart/runtime.cpp" \
    -o "$tmp/vm_pio_devices"
"$tmp/vm_pio_devices"

echo "vm_io_contracts (dev_bus + pio_retire + vcpu_io_normal + vm_pio_devices): PASS"
