#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)

# 1. Retired legacy directories/files must not exist.
for forbidden in hvpp/hv/abi hvpp/hv/host hvpp/hv/hvcpu.cpp hv/runtime hv/experiments hv/core; do
    if [ -e "$root/$forbidden" ]; then
        echo "FAIL: retired legacy path still exists: $forbidden" >&2
        exit 1
    fi
done

# 2. Zero code references to retired hv/abi/, hv/host/, or old ../../../hv/ from hvpp/hv/.
if grep -rnE '(hv/abi/|hv/host/)' "$root/hvpp" "$root/hv" "$root/krnl"     --exclude-dir=docs --exclude=README.md --exclude=arch_closure.sh >/dev/null 2>&1; then
    echo "FAIL: found forbidden reference to retired hv/abi/ or hv/host/" >&2
    exit 1
fi
if grep -rnE '#include[[:space:]]+"\.\./\.\./\.\./hv/' "$root/hvpp/hv" >/dev/null 2>&1; then
    echo "FAIL: hvpp/hv/ must be self-contained with zero includes to old hv/" >&2
    exit 1
fi

# 3. Strict unidirectional DAG: hvpp/hv/ must never include vm/, vmm/, mach/, or krnl/.
if grep -rnE '#include[[:space:]]+[<"].*(\.\./(vm|vmm|mach)/|krnl/)' "$root/hvpp/hv" >/dev/null 2>&1; then
    echo "FAIL: upward dependency found in hvpp/hv/" >&2
    exit 1
fi

# 3b. Strict transitive #include boundary under SYLE_KERNEL (including SMP + Nested):
# hvpp/mach/ must only contain mach.{hpp,cpp} and umach.{hpp,cpp}.
for extra in "$root"/hvpp/mach/umach_*; do
    if [ -e "$extra" ]; then
        echo "FAIL: forbidden extra mach runtime file exists: $extra" >&2
        exit 1
    fi
done
# Pure VM/Mach TUs and non-VMX krnl host glue must have ZERO direct or transitive
# dependency on hv/vmx/* or hv/svm/*. Only krnl/hv_host_mach.cpp (backend injection) and
# krnl/hv_host_nested.cpp (SYLE_NESTED_VMX primitive wiring) may reference hv/vmx/vmx_backend.hpp.
for f in "$root/hvpp/mach/mach.cpp" "$root/hvpp/mach/umach.cpp" "$root/hvpp/vm/vmem/guest_access.cpp" "$root/hvpp/vm/devices/pt_device.cpp" "$root/hvpp/vm/nested/orchestrator.cpp" "$root/krnl/hv_host_smp.cpp" "$root/krnl/hv_host_mem.cpp" "$root/krnl/hv_host_devs.cpp" "$root/krnl/hv_host_pci_vtd.cpp"; do
    deps=$(${CXX:-g++} -std=c++20 -MM -DSYLE_KERNEL -DSYLE_HOST_SMP -DSYLE_NESTED_VMX -I"$root/include" -I"$root/hv" -I"$root/hvpp" "$f")
    if printf '%s\n' "$deps" | grep -qE 'hv/(vmx|svm)/'; then
        echo "FAIL: $f has forbidden direct or transitive dependency on hv/vmx/ or hv/svm/ under SYLE_KERNEL" >&2
        exit 1
    fi
done
# Pure Mach/VM-layer TUs must have ZERO dependency on krnl/.
for f in "$root/hvpp/mach/mach.cpp" "$root/hvpp/mach/umach.cpp" "$root/hvpp/vm/vmem/guest_access.cpp" "$root/hvpp/vm/devices/pt_device.cpp" "$root/hvpp/vm/nested/orchestrator.cpp"; do
    deps=$(${CXX:-g++} -std=c++20 -MM -DSYLE_KERNEL -I"$root/include" -I"$root/hv" -I"$root/hvpp" "$f")
    if printf '%s\n' "$deps" | grep -qE 'krnl/'; then
        echo "FAIL: $f has forbidden dependency on krnl/" >&2
        exit 1
    fi
done

# 4. Freestanding C++20 -O2 gate across all pure hvpp/hv/ + vmm + vm + mach core TUs.
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
FLAGS="-std=c++20 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only -fno-pic -fno-pie -Wall -Wextra -Werror -O2"
for f in $(find "$root/hvpp/hv" -name '*.cpp' | sort)          "$root/hvpp/vmm/memmgr.cpp" "$root/hvpp/vmm/devmgr.cpp"          "$root/hvpp/vmm.cpp" "$root/hvpp/vmm_memory.cpp"          "$root/hvpp/vm/vm.cpp" "$root/hvpp/vm/bus.cpp" "$root/hvpp/vm/external_irq.cpp" "$root/hvpp/vm/exception_handler.cpp" "$root/hvpp/vm/devices/fw_devs.cpp" "$root/hvpp/vm/devices/legacy_isa.cpp" "$root/hvpp/vm/devices/pt_device.cpp" "$root/hvpp/support/compact_trace.cpp" "$root/hvpp/support/diag.cpp" "$root/hvpp/vm/devices/pic/masked.cpp" "$root/hvpp/vm/devices/pic/master.cpp" "$root/hvpp/vm/devices/pic/pic_master_04_glue.cpp" "$root/hvpp/vm/devices/pit/channel0.cpp" "$root/hvpp/vm/devices/uart/model.cpp" "$root/hvpp/vm/devices/uart/runtime.cpp" "$root/hvpp/vm/guest_control.cpp" "$root/hvpp/vm/irq/virq.cpp" "$root/hvpp/vm/irq/vlapic.cpp" "$root/hvpp/vm/irq/vtimer.cpp" "$root/hvpp/vm/nested/orchestrator.cpp" "$root/hvpp/vm/vcpu/events.cpp" "$root/hvpp/vm/vcpu/vcpu.cpp" "$root/hvpp/vm/vmem/guest_access.cpp" "$root/hvpp/vm/vmem/vmem.cpp" "$root/hvpp/mach/mach.cpp" "$root/hvpp/mach/umach.cpp"; do
    out="$tmp/$(basename "$f" .cpp)_$(printf '%s' "$f" | cksum | awk '{print $1}').o"
    ${CXX:-g++} $FLAGS -I"$root/include" -I"$root/hv" -I"$root/hvpp" -c "$f" -o "$out"
    if readelf -S "$out" | grep -qE '\.(init_array|fini_array|ctors|dtors)'; then
        echo "FAIL: $f emitted static constructor/destructor section" >&2
        exit 1
    fi
    if nm -u "$out" | grep -qE '__cxa|_Unwind|__gxx|_Znwm|_ZdlP'; then
        echo "FAIL: $f imported C++ runtime helper" >&2
        exit 1
    fi
done

for s in $(find "$root/hvpp/hv" -name '*.S' | sort); do
    out="$tmp/$(basename "$s" .S)_$(printf '%s' "$s" | cksum | awk '{print $1}').o"
    ${CC:-gcc} -g -fno-pie -c "$s" -o "$out"
done

echo "arch_closure (self-contained hv + 4-layer freestanding O2): PASS"
