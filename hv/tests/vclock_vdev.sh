#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -ffunction-sections -fdata-sections -Wl,--gc-sections \
    "$root/hvpp/vm/vclock.cpp" \
    "$root/hvpp/vm/devices/vdev.cpp" "$root/hvpp/vm/devices/ioapic.cpp" "$root/hvpp/vm/devices/pci_serial.cpp" "$root/hvpp/vm/devices/firmware_fwcfg.cpp" "$root/hvpp/vm/devices/acpi_tables.cpp" "$root/hvpp/vm/devices/virtio_blk/backend.cpp" "$root/hvpp/vm/devices/virtio_blk/transport.cpp" "$root/hvpp/vm/devices/virtio_blk/rw_backend.cpp" "$root/hvpp/vm/devices/virtio_blk/rw_transport.cpp" "$root/hvpp/vm/devices/hpet.cpp" \
    "$root/hvpp/vm/devices/pit/channel2.cpp" \
    "$root/hvpp/vm/devices/uart/model.cpp" \
    "$root/hvpp/vm/devices/pic/masked.cpp" \
    "$root/hvpp/vm/devices/legacy_isa.cpp" \
    "$root/hvpp/vm/devices/pit/channel0.cpp" \
    "$root/hvpp/vm/devices/pic/master.cpp" \
    "$root/hvpp/vm/devices/uart/runtime.cpp" \
    "$root/hvpp/vm/bus.cpp" "$root/hv/tests/pio_device_fixture.cpp" "$root/hvpp/vm/firmware_dispatch.cpp" \
    "$root/hvpp/tests/vclock_vdev.cpp" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
