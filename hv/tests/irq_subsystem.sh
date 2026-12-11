#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

# Freestanding C++20 compilation check + zero .init_array/.fini_array check.
for src in vlapic vtimer virq; do
    ${CXX:-c++} -std=c++20 -ffreestanding -fno-exceptions -fno-rtti \
        -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only \
        -Wall -Wextra -Werror -O2 \
        -c "$root/hvpp/vm/irq/$src.cpp" -o "$tmp/$src.o"
    if readelf -S "$tmp/$src.o" | grep -E '\.(init_array|fini_array|ctors|dtors)'; then
        echo "unexpected static constructor section in $src.o" >&2
        exit 1
    fi
done

# Freestanding no-libgcc link check (matching Linux firmware -O1/-O2 -mgeneral-regs-only -fno-pic -fno-pie).
cat > "$tmp/freestanding_caller.cpp" << 'CPP'
#include "hvpp/vm/irq/virq.hpp"

static syle::virq g_irq;

extern "C" uint32_t _start(uint64_t now_ns) noexcept {
    g_irq.reset();
    g_irq.admit_cpu(0u);
    g_irq.admit_cpu(65u);
    uint32_t total = g_irq.cpu_count();
    (void)g_irq.configure_gsi(1u, 0x31u, 0u, true, false);
    g_irq.set_gsi(1u, true);
    (void)g_irq.send_ipi(0u, {65u, 0x41u, syle::vlapic::mode_fixed_edge, false});
    uint8_t vec = 0;
    if (g_irq.next_irq(0u, vec))
        total += vec;
    g_irq.eoi(0u);
    if (auto *t = g_irq.timer(0u)) {
        t->set_vec(0x50u);
        t->set_masked(false);
        t->arm_once(now_ns + 100u);
    }
    if (g_irq.poll_timer(0u, now_ns + 100u))
        ++total;
    g_irq.clear_state();
    total += g_irq.cpu_count();
    g_irq.remove_cpu(65u);
    total += g_irq.cpu_count();
    return total;
}
CPP
for opt in -O1 -O2; do
    for src in vlapic vtimer virq; do
        ${CXX:-c++} -std=c++20 -ffreestanding -fno-exceptions -fno-rtti             -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only             -fno-pic -fno-pie -Wall -Wextra -Werror "$opt"             -I"$root" -c "$root/hvpp/vm/irq/$src.cpp" -o "$tmp/${src}_${opt}.o"
    done
    ${CXX:-c++} -std=c++20 -ffreestanding -fno-exceptions -fno-rtti         -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only         -fno-pic -fno-pie -Wall -Wextra -Werror "$opt"         -I"$root" -c "$tmp/freestanding_caller.cpp" -o "$tmp/caller_${opt}.o"
    if readelf -S "$tmp/caller_${opt}.o" | grep -E '\.(init_array|fini_array|ctors|dtors)'; then
        echo "unexpected static constructor section in caller_${opt}.o" >&2
        exit 1
    fi
    ${LD:-ld} -nostdlib -static -e _start         "$tmp/caller_${opt}.o"         "$tmp/vlapic_${opt}.o"         "$tmp/vtimer_${opt}.o"         "$tmp/virq_${opt}.o"         -o "$tmp/freestanding_link_${opt}.elf"
done

# Host ASan/UBSan contract test.
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -g -fsanitize=address,undefined -fno-sanitize-recover=all \
    "$root/hvpp/vm/irq/vlapic.cpp" \
    "$root/hvpp/vm/irq/vtimer.cpp" \
    "$root/hvpp/vm/irq/virq.cpp" \
    "$root/hvpp/vm/vm.cpp" \
    "$root/hvpp/vm/vclock.cpp" \
    "$root/hvpp/vm/scheduler.cpp" \
    "$root/hvpp/vm/exit_dispatch.cpp" \
    "$root/hvpp/hv/hv.cpp" "$root/hvpp/hv/hvcpu.cpp" \
    "$root/hvpp/tests/irq_subsystem.cpp" -o "$tmp/irq_subsystem"
ASAN_OPTIONS=detect_leaks=0 "$tmp/irq_subsystem"
