#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cxx=${CXX:-c++}

# 1. Freestanding compile + zero .init_array/.fini_array/.ctors/.dtors + no-libgcc bare link (-O1 and -O2)
cat >"$tmp/bare_entry.cpp" <<CPP
#include "$root/hvpp/vmm/memmgr.hpp"
#include "$root/hvpp/vmm/devmgr.hpp"

constinit syle::memmgr g_mm;
constinit syle::devmgr g_dm;

extern "C" void _start() {
    syle::mem_grant mg{};
    (void)g_mm.alloc(1, 4096, 0, mg);
    (void)g_mm.try_free(1, mg);
    (void)g_mm.reap(1);
    (void)g_mm.stats(1);
    syle::pt_grant pg{};
    (void)g_dm.assign(1, 0x0100u, pg);
    (void)g_dm.try_revoke(1, pg);
    (void)g_dm.reap(1);
    (void)g_dm.stats(1);
    for (;;) {}
}
CPP

for opt in -O1 -O2; do
    for src in \
        "$root/hvpp/vmm/memmgr.cpp" \
        "$root/hvpp/vmm/devmgr.cpp" \
        "$root/hvpp/mach/mach.cpp" \
        "$tmp/bare_entry.cpp"; do
        base=$(basename "$src" .cpp)
        "$cxx" -std=c++20 -ffreestanding -fno-exceptions -fno-rtti \
            -fno-threadsafe-statics -fno-use-cxa-atexit \
            -mno-red-zone -mgeneral-regs-only -fno-pic -fno-pie \
            -ffunction-sections -fdata-sections \
            -Wall -Wextra -Werror "$opt" -I"$root" -I"$root/hvpp" \
            -c "$src" -o "$tmp/${base}_${opt#-}.o"
        if readelf -SW "$tmp/${base}_${opt#-}.o" | grep -Eq '\.(init_array|fini_array|ctors|dtors)'; then
            echo "FAIL: global constructor/destructor section in $src ($opt)" >&2
            exit 1
        fi
        if nm -u "$tmp/${base}_${opt#-}.o" | grep -Eq '__(popcount|udiv|div|mod|mul|ash|lsh|clz|ctz|ffs)'; then
            echo "FAIL: libgcc helper in $src ($opt)" >&2
            exit 1
        fi
    done
    ld -nostdlib -static --gc-sections -e _start \
        "$tmp/bare_entry_${opt#-}.o" "$tmp/memmgr_${opt#-}.o" "$tmp/devmgr_${opt#-}.o" \
        -o "$tmp/bare_${opt#-}.elf"
done

# 2. Host ASan/UBSan 4-layer contract tests
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -ffunction-sections -fdata-sections -Wl,--gc-sections \
    "$root/hvpp/hv/hv.cpp" \
    "$root/hvpp/hv/hvcpu.cpp" \
    "$root/hvpp/vm/vm.cpp" \
    "$root/hvpp/vm/vmem/vmem.cpp" \
    "$root/hvpp/vm/vmem/vmem_regions.cpp" \
    "$root/hvpp/vm/vclock.cpp" \
    "$root/hvpp/vm/scheduler.cpp" \
    "$root/hvpp/vm/exit_dispatch.cpp" \
    "$root/hvpp/vm/bus.cpp" \
    "$root/hvpp/vm/devices/fw_devs.cpp" \
    "$root/hvpp/vm/vcpu/state.cpp" \
    "$root/hvpp/vmm/memmgr.cpp" \
    "$root/hvpp/vmm/devmgr.cpp" \
    "$root/hvpp/mach/mach.cpp" \
    "$root/hvpp/vmm.cpp" \
    "$root/hvpp/tests/vmm_mach.cpp" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
