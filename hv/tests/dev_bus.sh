#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cxx=${CXX:-c++}

# 1. Freestanding compile + zero .init_array/.fini_array/.ctors/.dtors + no-libgcc bare link (-O1 and -O2)
cat >"$tmp/bare_entry.cpp" <<CPP
#include "$root/hvpp/vm/bus.hpp"
#include "$root/hvpp/vm/devices/fw_devs.hpp"

constinit syle::bus g_bus;

extern "C" void _start() {
    (void)syle::vm_devices::register_firmware_stubs(g_bus);
    uint64_t v = 0;
    (void)g_bus.pio(0x92u, 1u, false, v);
    (void)g_bus.pio(0xaf00u, 4u, false, v);
    (void)g_bus.mmio(UINT64_C(0xfed40000), 1u, false, v);
    g_bus.tick(1000u);
    uint8_t vec = 0, dest = 0;
    (void)g_bus.poll_irq(vec, dest);
    (void)g_bus.try_close_all();
    syle::vm_devices::unregister_firmware_stubs(g_bus);
    for (;;) {}
}
CPP

for opt in -O1 -O2; do
    "$cxx" -std=c++20 -ffreestanding -fno-exceptions -fno-rtti \
        -fno-threadsafe-statics -fno-use-cxa-atexit \
        -mno-red-zone -mgeneral-regs-only -fno-pic -fno-pie \
        -ffunction-sections -fdata-sections \
        -Wall -Wextra -Werror "$opt" -I"$root" -I"$root/hvpp" \
        -c "$root/hvpp/vm/bus.cpp" -o "$tmp/bus_${opt#-}.o"
    "$cxx" -std=c++20 -ffreestanding -fno-exceptions -fno-rtti \
        -fno-threadsafe-statics -fno-use-cxa-atexit \
        -mno-red-zone -mgeneral-regs-only -fno-pic -fno-pie \
        -ffunction-sections -fdata-sections \
        -Wall -Wextra -Werror "$opt" -I"$root" -I"$root/hvpp" \
        -c "$root/hvpp/vm/devices/fw_devs.cpp" -o "$tmp/fw_devs_${opt#-}.o"
    "$cxx" -std=c++20 -ffreestanding -fno-exceptions -fno-rtti \
        -fno-threadsafe-statics -fno-use-cxa-atexit \
        -mno-red-zone -mgeneral-regs-only -fno-pic -fno-pie \
        -ffunction-sections -fdata-sections \
        -Wall -Wextra -Werror "$opt" -I"$root" -I"$root/hvpp" \
        -c "$tmp/bare_entry.cpp" -o "$tmp/bare_${opt#-}.o"
    for obj in "$tmp/bus_${opt#-}.o" "$tmp/fw_devs_${opt#-}.o" "$tmp/bare_${opt#-}.o"; do
        if readelf -SW "$obj" | grep -Eq '\.(init_array|fini_array|ctors|dtors)'; then
            echo "FAIL: global constructor/destructor section in $obj" >&2
            exit 1
        fi
    done
    ld -nostdlib -static --gc-sections -e _start \
        "$tmp/bare_${opt#-}.o" "$tmp/bus_${opt#-}.o" "$tmp/fw_devs_${opt#-}.o" \
        -o "$tmp/bare_${opt#-}.elf"
done

# 2. Host ASan/UBSan contract tests
"$cxx" -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -ffunction-sections -fdata-sections -Wl,--gc-sections \
    "$root/hvpp/tests/dev_bus.cpp" "$root/hvpp/vm/bus.cpp" "$root/hvpp/vm/devices/fw_devs.cpp" \
    -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
