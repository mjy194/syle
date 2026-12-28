#!/bin/sh
set -eu

ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
CXX="${CXX:-g++}"
NM="${NM:-nm}"
READELF="${READELF:-readelf}"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

FS_FLAGS="-std=c++20 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only -Wall -Wextra -Werror"

check_obj_clean() {
    obj="$1"
    label="$2"
    if "$READELF" -S "$obj" | grep -Eq '\.(init_array|fini_array|ctors|dtors)'; then
        echo "FAIL: $label emitted forbidden static constructor/destructor sections" >&2
        exit 1
    fi
    if "$NM" -u "$obj" | grep -Eq '__cxa_|__gxx_personality|_Unwind_|_Znwm|_ZdlPv'; then
        echo "FAIL: $label references forbidden C++ runtime helpers" >&2
        exit 1
    fi
}

# 0. Legacy krnl/hv_host_* glue files must be completely dismantled.
for legacy in "$ROOT"/krnl/hv_host_*; do
    if [ -e "$legacy" ]; then
        echo "FAIL: legacy glue file still present: $legacy" >&2
        exit 1
    fi
done

# 1. Public headers: standalone freestanding compile (-O1 and -O2) + zero C++ runtime + no forbidden symbols/macros.
for hdr in cpu.hpp mem.hpp dev.hpp diag.hpp; do
    p="$ROOT/include/krnl/$hdr"
    if grep -Eq 'struct svc\b|::ref\(\)|acpi_rsdp|SYLE_WINDOWS_GUEST|SYLE_DOMAIN_PROBE|SYLE_NESTED_VMX|SYLE_UEFI_ROM_EMBEDDED' "$p"; then
        echo "FAIL: include/krnl/$hdr contains forbidden legacy/guest/ACPI identifier" >&2
        exit 1
    fi
    src="$TMP/check_${hdr}.cpp"
    printf '#include "%s"\nint krnl_hdr_probe() noexcept { return 0; }\n' "$p" > "$src"
    for opt in -O1 -O2; do
        obj="$TMP/check_${hdr}${opt}.o"
        $CXX $FS_FLAGS $opt -c "$src" -o "$obj"
        check_obj_clean "$obj" "include/krnl/$hdr ($opt)"
    done
    deps="$($CXX -std=c++20 -MM "$src")"
    if printf '%s\n' "$deps" | grep -Eq '(^|[ /])(hvpp/|hv/|include/hv/|krnl/hv_host_|krnl/vmm/)'; then
        echo "FAIL: include/krnl/$hdr has reverse dependency on hv/hvpp/vmm" >&2
        exit 1
    fi
    if [ "$hdr" != "dev.hpp" ] && printf '%s\n' "$deps" | grep -Eq 'include/krnl/dev\.hpp|krnl/devices/'; then
        echo "FAIL: include/krnl/$hdr illegally depends on dev subsystem" >&2
        exit 1
    fi
    if printf '%s\n' "$deps" | grep -Eq 'include/syle/boot\.h'; then
        echo "FAIL: include/krnl/$hdr leaks include/syle/boot.h" >&2
        exit 1
    fi
done

# 2. Core krnl TUs: freestanding compile (-O1 and -O2), zero .init_array/runtime helpers, acyclic deps, guest-OS agnostic.
KRNL_TUS="
krnl/acpi/acpi.cpp
krnl/cpu/subsystem.cpp
krnl/cpu/smp_bringup.cpp
krnl/mem/memory.cpp
krnl/paging/page.cpp
krnl/devices/dev.cpp
krnl/devices/vtd_iommu.cpp
krnl/diag/diag.cpp
krnl/diag/ckpt.cpp
"

for tu in $KRNL_TUS; do
    p="$ROOT/$tu"
    if grep -Eq 'SYLE_WINDOWS_GUEST|SYLE_DOMAIN_PROBE|SYLE_NESTED_VMX|SYLE_UEFI_ROM_EMBEDDED' "$p"; then
        echo "FAIL: $tu contains guest-OS or experiment macro" >&2
        exit 1
    fi
    for opt in -O1 -O2; do
        obj="$TMP/$(echo "$tu" | tr '/' '_')${opt}.o"
        $CXX $FS_FLAGS $opt -DSYLE_KERNEL -I"$ROOT/include" -c "$p" -o "$obj"
        check_obj_clean "$obj" "$tu ($opt, -DSYLE_KERNEL)"
    done
    deps="$($CXX -std=c++20 -DSYLE_KERNEL -I"$ROOT/include" -MM "$p")"
    if printf '%s\n' "$deps" | grep -Eq '(^|[ /])(hvpp/|hv/|include/hv/|krnl/hv_host_|krnl/vmm/)'; then
        echo "FAIL: $tu has reverse dependency on hv/hvpp/vmm" >&2
        exit 1
    fi
    case "$tu" in
        krnl/cpu/*|krnl/mem/*|krnl/paging/*|krnl/diag/diag.cpp)
            if printf '%s\n' "$deps" | grep -Eq 'include/krnl/dev\.hpp|krnl/devices/'; then
                echo "FAIL: $tu violates acyclic rule by depending on dev" >&2
                exit 1
            fi
            ;;
    esac
done

# 3. krnl/vmm/ TUs: freestanding compile (-O1/-O2, -DSYLE_KERNEL), zero C++ runtime, zero penetration into krnl/*/internal.hpp or low-level krnl internals.
VMM_TUS="
krnl/vmm/mach.cpp
krnl/vmm/smp.cpp
krnl/vmm/mem.cpp
krnl/vmm/devs.cpp
krnl/vmm/pci_vtd.cpp
krnl/vmm/nested.cpp
"

for f in "$ROOT"/krnl/vmm/*; do
    if grep -Eq '\bacpi_rsdp\b' "$f"; then
        echo "FAIL: $f still references acpi_rsdp" >&2
        exit 1
    fi
done

for tu in $VMM_TUS; do
    p="$ROOT/$tu"
    extra_defs=""
    if [ "$tu" = "krnl/vmm/nested.cpp" ]; then
        extra_defs="-DSYLE_NESTED_VMX"
    fi
    for opt in -O1 -O2; do
        obj="$TMP/$(echo "$tu" | tr '/' '_')${opt}.o"
        $CXX $FS_FLAGS $opt -DSYLE_KERNEL $extra_defs -I"$ROOT/include" -I"$ROOT/hvpp" -c "$p" -o "$obj"
        check_obj_clean "$obj" "$tu ($opt, -DSYLE_KERNEL)"
    done
    deps="$($CXX -std=c++20 -DSYLE_KERNEL $extra_defs -I"$ROOT/include" -I"$ROOT/hvpp" -MM "$p")"
    if printf '%s\n' "$deps" | grep -Eq 'krnl/[^[:space:]]*/internal\.hpp|krnl/(acpi|arch|boot|cpu|diag|io|mem|paging|user)/|krnl/devices/(platform_policy\.h|virtio_blk/)'; then
        echo "FAIL: $tu penetrates forbidden krnl internal headers" >&2
        printf '%s\n' "$deps" >&2
        exit 1
    fi
done

# 4. ASan + UBSan runtime unit tests for acpi, cpu, mem, diag, and dev.
$CXX -std=c++20 -g -O1 -pthread -Wall -Wextra -Werror -UNDEBUG \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$ROOT/include" \
    "$ROOT/krnl/tests/krnl_subsystems.cpp" \
    "$ROOT/krnl/acpi/acpi.cpp" \
    "$ROOT/krnl/cpu/subsystem.cpp" \
    "$ROOT/krnl/mem/memory.cpp" \
    "$ROOT/krnl/diag/diag.cpp" \
    "$ROOT/krnl/diag/ckpt.cpp" \
    "$ROOT/krnl/devices/dev.cpp" \
    -o "$TMP/krnl_subsystems"
"$TMP/krnl_subsystems"

echo "PASS krnl_subsystems: 4 headers + 9 core TUs + 6 vmm TUs freestanding (-O1/-O2, -DSYLE_KERNEL), acyclic deps, zero hv_host_*, ACPI/internal closure, runtime unit tests"
