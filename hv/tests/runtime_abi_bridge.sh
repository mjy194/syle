#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -c "$root/hvpp/vm/devices/pic/masked.cpp" -o "$tmp/masked.o"
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -c "$root/hvpp/vm/devices/pit/channel2.cpp" -o "$tmp/channel2.o"
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -c "$root/hvpp/vm/devices/uart/model.cpp" -o "$tmp/uart_model.o"
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -c "$root/hvpp/vm/devices/uart/runtime.cpp" -o "$tmp/uart_rt.o"
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -c "$root/hvpp/vm/devices/pic/master.cpp" -o "$tmp/pic_master.o"
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -c "$root/hvpp/vm/devices/pit/channel0.cpp" -o "$tmp/pit0.o"
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -c "$root/hvpp/vm/devices/legacy_isa.cpp" -o "$tmp/legacy_isa.o"
c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -ffunction-sections -fdata-sections -Wl,--gc-sections \
    "$root/hvpp/vm/bus.cpp" "$root/hv/tests/pio_device_fixture.cpp" "$root/hvpp/vm/firmware_dispatch.cpp" \
    "$root/hvpp/hv/hv.cpp" \
    "$root/hvpp/vm/vm.cpp" \
    "$root/hvpp/vm/vclock.cpp" \
    "$root/hvpp/vm/scheduler.cpp" "$root/hvpp/vm/exit_dispatch.cpp" \
    "$root/hvpp/vmm.cpp" \
    "$root/hvpp/compat/legacy_bridge.cpp" \
    "$root/hvpp/compat/device_bridge.cpp" \
    "$root/hvpp/vm/devices/vdev.cpp" "$root/hvpp/vm/devices/ioapic.cpp" "$root/hvpp/vm/devices/pci_serial.cpp" "$root/hvpp/vm/devices/firmware_fwcfg.cpp" "$root/hvpp/vm/devices/acpi_tables.cpp" "$root/hvpp/vm/devices/virtio_blk/backend.cpp" "$root/hvpp/vm/devices/virtio_blk/transport.cpp" "$root/hvpp/vm/devices/virtio_blk/rw_backend.cpp" "$root/hvpp/vm/devices/virtio_blk/rw_transport.cpp" \
    "$root/hvpp/vm/devices/pio_adapters.cpp" \
    "$root/hvpp/vm/devices/hpet.cpp" \
    "$root/hvpp/tests/runtime_abi_bridge.cpp" \
    "$tmp/masked.o" "$tmp/channel2.o" "$tmp/uart_model.o" "$tmp/uart_rt.o" \
    "$tmp/pic_master.o" "$tmp/pit0.o" "$tmp/legacy_isa.o" \
    -o "$tmp/test"
"$tmp/test"
