#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

# 1. Host behavioral tests (ASan + UBSan)
${CXX:-g++} -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -I"$root/include" -I"$root/hv" -I"$root/hvpp" \
    "$root/hvpp/tests/hv_core_design.cpp" \
    "$root/hvpp/hv/hv.cpp" \
    "$root/hvpp/hv/domain.cpp" "$root/hvpp/hv/slat.cpp" \
    "$root/hvpp/hv/hvdev.cpp" \
    "$root/hvpp/hv/vmx/ept.cpp" \
    "$root/hvpp/hv/vmx/nested/nested_ept.cpp" \
    "$root/hvpp/hv/vmx/nested/nested_vmx.cpp" \
    "$root/hvpp/hv/vmx/vp.cpp" \
    "$root/hvpp/hv/vmx/vp_nested.cpp" \
    "$root/hvpp/hv/vmx/session.cpp" \
    "$root/hvpp/hv/vmx/vmx_entry.S" \
    "$root/hvpp/hv/svm/svm_backend.cpp" \
    "$root/hvpp/hv/svm/svm_nested_engine.cpp" \
    -o "$tmp/hv_core_design"
ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0} "$tmp/hv_core_design"

# 2. Freestanding C++20 bare-metal link check (-O1 and -O2): zero .init_array / __cxa / operator delete
cat > "$tmp/bare_hv.cpp" << EOF
#include <hv/hv.hpp>
#include "$root/hvpp/hv/hvdev.hpp"
#include <hv/vp.hpp>
#include <new>
#include "$root/hvpp/hv/vmx/vmx_backend.hpp"
#include "$root/hvpp/hv/svm/svm_backend.hpp"

alignas(syle::domain) static std::byte domain_storage[sizeof(syle::domain)];

extern "C" void _start(void) {
    syle::hv host_hv{};
    auto &domain = *::new (domain_storage) syle::domain{};
    syle::hvdev dev{};
    syle::host_ops ops{};
    syle::stage2_table_ops tables{};
    syle::stage2_control_ops control{};
    (void)host_hv.init_backend<syle::vmx::backend>(ops);
    (void)host_hv.create_domain(domain, {});
    (void)domain.init_slat(48u, tables, control);
    (void)domain.create_vp(0u);
    if (auto *cpu = domain.get_vp(0u))
        (void)cpu->bind_pcpu(0u);
    (void)domain.destroy_vp(0u);
    (void)domain.close();
    domain.~domain();
    (void)host_hv.shutdown_backend();
    (void)dev.probed();
    for (;;) {}
}
EOF

# Match the kernel ABI even when the host compiler enables stack protection by default.
FLAGS="-std=c++20 -ffreestanding -fno-stack-protector -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only -fno-pic -fno-pie -Wall -Wextra -Werror"

for opt in -O1 -O2; do
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" -c "$tmp/bare_hv.cpp" -o "$tmp/bare_hv_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" -c "$root/hvpp/hv/hv.cpp" -o "$tmp/hv_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" -c "$root/hvpp/hv/domain.cpp" -o "$tmp/domain_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" -c "$root/hvpp/hv/slat.cpp" -o "$tmp/slat_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" -c "$root/hvpp/hv/hvdev.cpp" -o "$tmp/hvdev_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" -c "$root/hvpp/hv/vmx/ept.cpp" -o "$tmp/ept_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" -c "$root/hvpp/hv/vmx/nested/nested_ept.cpp" -o "$tmp/nested_ept_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" -c "$root/hvpp/hv/vmx/nested/nested_vmx.cpp" -o "$tmp/nested_vmx_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" -c "$root/hvpp/hv/vmx/vp.cpp" -o "$tmp/vmx_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" -c "$root/hvpp/hv/vmx/vp_nested.cpp" -o "$tmp/vmx_nested_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" -c "$root/hvpp/hv/vmx/session.cpp" -o "$tmp/pcpu_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" -c "$root/hvpp/hv/svm/svm_backend.cpp" -o "$tmp/svm_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" -c "$root/hvpp/hv/svm/svm_nested_engine.cpp" -o "$tmp/svm_nested_${opt#-}.o"

    # The real domain constructor may lower fixed backing initialization to C
    # memset. Use the same kernel freestanding primitives, not a host runtime.
    mem="$tmp/memory_${opt#-}.o"
    ${CC:-gcc} -std=c11 -ffreestanding -fno-stack-protector -fno-pic -fno-pie -mno-red-zone -mgeneral-regs-only \
        -Wall -Wextra -Werror $opt -c "$root/krnl/boot/firmware_probe_mem.c" -o "$mem"

    ${CC:-gcc} -c "$root/hvpp/hv/vmx/vmx_entry.S" -o "$tmp/vmx_entry_${opt#-}.o"
    ld -nostdlib -static -e _start \
        "$mem" \
        "$tmp/bare_hv_${opt#-}.o" "$tmp/hv_${opt#-}.o" "$tmp/domain_${opt#-}.o" "$tmp/slat_${opt#-}.o" \
        "$tmp/hvdev_${opt#-}.o" "$tmp/ept_${opt#-}.o" \
        "$tmp/nested_ept_${opt#-}.o" "$tmp/nested_vmx_${opt#-}.o" \
        "$tmp/vmx_${opt#-}.o" "$tmp/vmx_nested_${opt#-}.o" "$tmp/pcpu_${opt#-}.o" "$tmp/vmx_entry_${opt#-}.o" "$tmp/svm_${opt#-}.o" "$tmp/svm_nested_${opt#-}.o" \
        -o "$tmp/bare_hv_${opt#-}.elf"

    for obj in "$mem" "$tmp/bare_hv_${opt#-}.o" "$tmp/hv_${opt#-}.o" "$tmp/domain_${opt#-}.o" "$tmp/slat_${opt#-}.o" \
               "$tmp/hvdev_${opt#-}.o" "$tmp/nested_ept_${opt#-}.o" "$tmp/nested_vmx_${opt#-}.o" "$tmp/vmx_${opt#-}.o" "$tmp/vmx_nested_${opt#-}.o" "$tmp/pcpu_${opt#-}.o" "$tmp/vmx_entry_${opt#-}.o" "$tmp/svm_${opt#-}.o" "$tmp/svm_nested_${opt#-}.o"; do
        if readelf -S "$obj" | grep -qE '\.(init_array|fini_array|ctors|dtors)'; then
            echo "FAIL: $obj emitted static constructor/destructor section" >&2
            exit 1
        fi
        if nm -u "$obj" | grep -qE '__cxa|_Unwind|__gxx|_Znwm|_ZdlP'; then
            echo "FAIL: $obj imported C++ runtime helper" >&2
            exit 1
        fi
    done
done

echo "hv_core_design (host + bare-metal O1/O2): PASS"
