#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    "$root/hv/core/instance.c" "$root/hvpp/vm/guest_control.cpp" \
    "$root/hvpp/hv/hv.cpp" "$root/hvpp/vm/vm.cpp" "$root/hvpp/vm/vclock.cpp" "$root/hvpp/vm/scheduler.cpp" "$root/hvpp/vm/exit_dispatch.cpp" "$root/hvpp/vmm.cpp" "$root/hvpp/compat/legacy_bridge.cpp" \
    "$root/hv/tests/instance.c" -o "$build/instance"
ASAN_OPTIONS=detect_leaks=0 "$build/instance"
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    "$root/hv/core/instance.c" "$root/hvpp/vm/guest_control.cpp" \
    "$root/hvpp/hv/hv.cpp" "$root/hvpp/vm/vm.cpp" "$root/hvpp/vm/vclock.cpp" "$root/hvpp/vm/scheduler.cpp" "$root/hvpp/vm/exit_dispatch.cpp" "$root/hvpp/vmm.cpp" "$root/hvpp/compat/legacy_bridge.cpp" \
    "$root/hv/tests/management_resources.c" -o "$build/management"
ASAN_OPTIONS=detect_leaks=0 "$build/management"
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    "$root/hvpp/hv/hv.cpp" "$root/hvpp/vm/vm.cpp" "$root/hvpp/vm/vclock.cpp" "$root/hvpp/vm/scheduler.cpp" "$root/hvpp/vm/exit_dispatch.cpp" "$root/hvpp/vmm.cpp" "$root/hvpp/compat/legacy_bridge.cpp" \
    "$root/hvpp/vm/devices/vdev.cpp" "$root/hvpp/vm/devices/ioapic.cpp" "$root/hvpp/vm/devices/pci_serial.cpp" "$root/hvpp/vm/devices/firmware_fwcfg.cpp" "$root/hvpp/vm/devices/acpi_tables.cpp" "$root/hvpp/vm/devices/virtio_blk/backend.cpp" "$root/hvpp/vm/devices/virtio_blk/transport.cpp" "$root/hvpp/vm/devices/virtio_blk/rw_backend.cpp" "$root/hvpp/vm/devices/virtio_blk/rw_transport.cpp" "$root/hvpp/vm/devices/pio_adapters.cpp" "$root/hvpp/vm/devices/hpet.cpp" \
    "$root/hvpp/vm/devices/pit/channel2.cpp" "$root/hvpp/vm/devices/pit/channel0.cpp" \
    "$root/hvpp/vm/devices/pic/masked.cpp" "$root/hvpp/vm/devices/pic/master.cpp" \
    "$root/hvpp/vm/devices/uart/model.cpp" "$root/hvpp/vm/devices/uart/runtime.cpp" "$root/hvpp/vm/devices/legacy_isa.cpp" \
    "$root/hvpp/tests/cpp_management.cpp" -o "$build/cpp-management"
ASAN_OPTIONS=detect_leaks=0:handle_sigill=0 "$build/cpp-management"
