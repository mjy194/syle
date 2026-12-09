#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

# Freestanding C++20 compilation + zero .init_array/.fini_array + no-libgcc link gate (-O1 and -O2).
cat > "$tmp/freestanding_caller.cpp" << 'CPP'
#include "hvpp/vm/vcpu/cpu_model.hpp"
#include "hvpp/vm/vcpu/exc_unit.hpp"
#include "hvpp/vm/vcpu/idle_pol.hpp"

static syle::cpu_model g_model;
static syle::exc_unit g_exc;
static syle::idle_pol g_idle;
static uint64_t g_last_val;

static bool stub_wr(void *, uint32_t, uint64_t v) noexcept {
    g_last_val = v;
    return true;
}

static bool stub_rd(void *, uint32_t, uint64_t *out) noexcept {
    *out = g_last_val;
    return true;
}

extern "C" uint32_t _start(uint64_t rip) noexcept {
    g_model.configure(syle::cpu_model_cfg::firmware_mode(UINT64_C(0x6f0), false));
    syle::host_caps h{1u, 0x80000008u, syle::cpu_model_cfg::kFwBaseEdx, syle::cpu_model_cfg::kFwBaseExtEdx, 39u, 48u};
    syle::cpuid_leaf leaf{};
    uint32_t acc = g_model.cpuid(h, 1u, 0u, leaf) ? leaf.edx : 0u;
    syle::cr_state cur{0x10u, 0x2000u, 0x20u, 0x100u, false}, next{};
    if (g_model.write_cr(cur, 0x100000u, syle::cr_reg::cr0, 0x80000011u, next))
        acc += static_cast<uint32_t>(next.cr0);

    g_exc.reset();
    if (g_exc.stage_irq(0x42u, stub_wr, nullptr) && g_exc.verify_entry(stub_rd, nullptr) &&
        g_exc.complete(true, 10u, 0u, 0u, stub_wr, nullptr))
        ++acc;

    g_idle.reset();
    if (g_idle.enter_halt(rip, 0x202u, 0u, stub_wr, nullptr) == syle::idle_rc::committed &&
        g_idle.after_halt(true, true, true, 1u, rip + 1u, 0x202u, 0u, 0u, 0u, 0x400u, 0u, 0u, 0u, stub_wr, nullptr) ==
            syle::idle_rc::committed &&
        g_idle.retire_pause(0x202u, 0u, rip + 2u, stub_wr, nullptr) == syle::idle_rc::committed)
        acc += static_cast<uint32_t>(g_idle.halts() + g_idle.wakeups() + g_idle.pauses());
    return acc;
}
CPP

for opt in -O1 -O2; do
    for src in cpu_model exc_unit idle_pol; do
        ${CXX:-c++} -std=c++20 -ffreestanding -fno-exceptions -fno-rtti \
            -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only \
            -fno-pic -fno-pie -Wall -Wextra -Werror "$opt" \
            -I"$root" -c "$root/hvpp/vm/vcpu/$src.cpp" -o "$tmp/${src}_${opt}.o"
        if readelf -S "$tmp/${src}_${opt}.o" | grep -E '\.(init_array|fini_array|ctors|dtors)'; then
            echo "unexpected static constructor section in ${src}_${opt}.o" >&2
            exit 1
        fi
    done
    ${CXX:-c++} -std=c++20 -ffreestanding -fno-exceptions -fno-rtti \
        -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only \
        -fno-pic -fno-pie -Wall -Wextra -Werror "$opt" \
        -I"$root" -c "$tmp/freestanding_caller.cpp" -o "$tmp/caller_${opt}.o"
    if readelf -S "$tmp/caller_${opt}.o" | grep -E '\.(init_array|fini_array|ctors|dtors)'; then
        echo "unexpected static constructor section in caller_${opt}.o" >&2
        exit 1
    fi
    ${LD:-ld} -nostdlib -static -e _start \
        "$tmp/caller_${opt}.o" \
        "$tmp/cpu_model_${opt}.o" \
        "$tmp/exc_unit_${opt}.o" \
        "$tmp/idle_pol_${opt}.o" \
        -o "$tmp/freestanding_link_${opt}.elf"
done

# Host ASan/UBSan contract test.
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$root/hvpp/vm/vcpu/cpu_model.cpp" \
    "$root/hvpp/vm/vcpu/exc_unit.cpp" \
    "$root/hvpp/vm/vcpu/idle_pol.cpp" \
    "$root/hvpp/tests/vcpu_units.cpp" -o "$tmp/vcpu_units"
ASAN_OPTIONS=detect_leaks=0 "$tmp/vcpu_units"
