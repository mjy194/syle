#!/bin/sh
set -eu

ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
CC="${CC:-gcc}"
CXX="${CXX:-g++}"
NM="${NM:-nm}"
READELF="${READELF:-readelf}"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

FS_C_FLAGS="-std=c11 -ffreestanding -mno-red-zone -mgeneral-regs-only -Wall -Wextra -Werror"
FS_CXX_FLAGS="-std=c++20 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only -Wall -Wextra -Werror"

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

# Resolve `-MM` prerequisites to normalized repo-relative paths.
normalize_mm_deps() {
    raw_deps="$1"
    python3 - "$ROOT" "$raw_deps" <<'PYEOF'
import os, sys

root = os.path.realpath(sys.argv[1])
joined = sys.argv[2].replace("\\\r\n", " ").replace("\\\n", " ").strip()
parts = joined.split(":", 1)
if len(parts) != 2:
    sys.stderr.write("FAIL: malformed -MM output\n")
    sys.exit(1)
for tok in parts[1].split():
    cand = tok if os.path.isabs(tok) else os.path.join(os.getcwd(), tok)
    norm = os.path.realpath(cand)
    if norm.startswith(root + "/"):
        print(norm[len(root) + 1:])
    else:
        print(norm)
PYEOF
}

# 0. Legacy krnl/hv_host_* glue files, krnl/vmm/, top-level vmm/, and stray root files under krnl/ must not exist.
for legacy in "$ROOT"/krnl/hv_host_*; do
    if [ -e "$legacy" ]; then
        echo "FAIL: legacy glue file still present: $legacy" >&2
        exit 1
    fi
done
if [ -e "$ROOT/krnl/vmm" ]; then
    echo "FAIL: krnl/vmm must not exist inside krnl/" >&2
    exit 1
fi
if [ -e "$ROOT/vmm" ]; then
    echo "FAIL: top-level vmm/ must not exist" >&2
    exit 1
fi
if [ -e "$ROOT/krnl/io" ]; then
    echo "FAIL: retired directory krnl/io/ must not exist" >&2
    exit 1
fi
for entry in "$ROOT"/krnl/*; do
    if [ ! -d "$entry" ]; then
        echo "FAIL: stray non-directory file in krnl/ root: ${entry#"$ROOT/"}" >&2
        exit 1
    fi
done
if find "$ROOT/krnl" \( -path "$ROOT/krnl/tests" -o -path "$ROOT/krnl/host-tests" \) -prune -o -name 'linux_*.asl' -print | grep -q .; then
    echo "FAIL: guest ASL artifact linux_*.asl found under krnl/" >&2
    exit 1
fi

# 1. Public headers: standalone freestanding compile (-O1 and -O2) + zero C++ runtime + no forbidden symbols/macros.
for hdr in cpu.hpp mem.hpp dev.hpp diag.hpp user.hpp; do
    p="$ROOT/include/krnl/$hdr"
    if grep -Eq 'struct svc\b|::ref\(\)|acpi_rsdp|SYLE_WINDOWS_GUEST|SYLE_DOMAIN_PROBE|SYLE_NESTED_VMX|SYLE_UEFI_ROM_EMBEDDED' "$p"; then
        echo "FAIL: include/krnl/$hdr contains forbidden legacy/guest/ACPI identifier" >&2
        exit 1
    fi
    src="$TMP/check_${hdr}.cpp"
    printf '#include "%s"\nint krnl_hdr_probe() noexcept { return 0; }\n' "$p" > "$src"
    for opt in -O1 -O2; do
        obj="$TMP/check_${hdr}${opt}.o"
        $CXX $FS_CXX_FLAGS $opt -c "$src" -o "$obj"
        check_obj_clean "$obj" "include/krnl/$hdr ($opt)"
    done
    raw_deps="$($CXX -std=c++20 -MM "$src")"
    deps="$(normalize_mm_deps "$raw_deps")"
    if printf '%s\n' "$deps" | grep -Eq '^(hvpp/|hv/|include/hv/|vmm/|mach/|krnl/hv_host_|krnl/vmm/)'; then
        echo "FAIL: include/krnl/$hdr has reverse dependency on hv/hvpp/vmm/mach" >&2
        exit 1
    fi
    if [ "$hdr" != "dev.hpp" ] && printf '%s\n' "$deps" | grep -Eq '^(include/krnl/dev\.hpp|krnl/devices/)'; then
        echo "FAIL: include/krnl/$hdr illegally depends on dev subsystem" >&2
        exit 1
    fi
    if printf '%s\n' "$deps" | grep -Eq '^include/syle/boot\.h$'; then
        echo "FAIL: include/krnl/$hdr leaks include/syle/boot.h" >&2
        exit 1
    fi
done

# 2. Enumerate ALL production C/C++ source files under krnl/ (excluding krnl/tests/ and krnl/host-tests/).
TU_LIST="$TMP/krnl_prod_tus.list"
find "$ROOT/krnl" \
    \( -path "$ROOT/krnl/tests" -o -path "$ROOT/krnl/host-tests" \) -prune -o \
    \( -name '*.c' -o -name '*.cpp' \) -print | sort > "$TU_LIST"

TU_COUNT="$(wc -l < "$TU_LIST" | tr -d ' ')"
if [ "$TU_COUNT" -lt 30 ]; then
    echo "FAIL: unexpected low production TU count under krnl/: $TU_COUNT" >&2
    exit 1
fi

while IFS= read -r p; do
    tu="${p#"$ROOT/"}"
    safe_name="$(printf '%s' "$tu" | tr '/.' '__')"
    extra_c_flags=""
    if [ "$tu" = "krnl/devices/host_block.c" ]; then
        extra_c_flags="-Wno-missing-field-initializers"
    fi

    # 2a. -MM dependency closure: zero direct/transitive dependency on hv/, hvpp/, include/hv/, vmm/, efi/src/,
    # krnl/vmm/, krnl/hv_host_*, or deprecated include/syle/host_{memory,context,debug,console,dma}.h.
    case "$tu" in
        *.cpp)
            raw_deps="$($CXX -std=c++20 -DSYLE_KERNEL -I"$ROOT/include" -MM "$p")"
            ;;
        *.c)
            raw_deps="$($CC -std=c11 -DSYLE_KERNEL -I"$ROOT/include" -MM "$p")"
            ;;
    esac
    deps="$(normalize_mm_deps "$raw_deps")"
    if printf '%s\n' "$deps" | grep -Eq '^(hvpp/|hv/|include/hv/|vmm/|efi/src/|krnl/hv_host_|krnl/vmm/|include/syle/host_(memory|context|debug|console|dma)\.h$)'; then
        echo "FAIL: $tu has forbidden direct/transitive dependency:" >&2
        printf '%s\n' "$deps" | grep -E '^(hvpp/|hv/|include/hv/|vmm/|efi/src/|krnl/hv_host_|krnl/vmm/|include/syle/host_(memory|context|debug|console|dma)\.h$)' >&2
        exit 1
    fi
    if grep -Eq 'SYLE_WINDOWS_GUEST|SYLE_KERNEL_DEBUG_NESTED' "$p"; then
        echo "FAIL: $tu contains forbidden guest/nested macro (SYLE_WINDOWS_GUEST / SYLE_KERNEL_DEBUG_NESTED)" >&2
        exit 1
    fi
    case "$tu" in
        krnl/mem/*)
            if grep -Eq 'acpi_rsdp' "$p"; then
                echo "FAIL: $tu references forbidden acpi_rsdp inside krnl/mem/" >&2
                exit 1
            fi
            if grep -Eq 'extern[[:space:]]+"C".*(pmm_|paging_|page_impl_)|\b(pmm_init|pmm_address_limit|pmm_alloc_page|pmm_alloc_page_below|pmm_alloc_page_above|pmm_alloc_page_between|pmm_free_page|pmm_get_stats)\b' "$p"; then
                echo "FAIL: $tu contains forbidden legacy pmm_* C glue in krnl/mem/" >&2
                exit 1
            fi
            ;;
        krnl/paging/*)
            if grep -Eq 'extern[[:space:]]+"C".*(pmm_|paging_|page_impl_)|\b(paging_init|paging_phys_to_virt|paging_map_mmio|paging_map_mmio_wc|paging_page_rw_wb|paging_root|page_impl_)\b' "$p"; then
                echo "FAIL: $tu contains forbidden legacy paging_*/page_impl_* glue in krnl/paging/" >&2
                exit 1
            fi
            ;;
    esac

    # 2b. Freestanding compile (-O1 and -O2, -DSYLE_KERNEL) + object cleanliness.
    for opt in -O1 -O2; do
        obj="$TMP/${safe_name}${opt}.o"
        case "$tu" in
            *.cpp)
                $CXX $FS_CXX_FLAGS $opt -DSYLE_KERNEL -I"$ROOT/include" -c "$p" -o "$obj"
                ;;
            *.c)
                $CC $FS_C_FLAGS $extra_c_flags $opt -DSYLE_KERNEL -I"$ROOT/include" -c "$p" -o "$obj"
                ;;
        esac
        check_obj_clean "$obj" "$tu ($opt, -DSYLE_KERNEL)"
        case "$tu" in
            krnl/mem/*|krnl/paging/*)
                if "$NM" -g --defined-only "$obj" | awk '{print $3}' | grep -Eq '^(pmm_|paging_|page_impl_)'; then
                    echo "FAIL: $tu ($opt) exports forbidden legacy C glue symbol(s):" >&2
                    "$NM" -g --defined-only "$obj" | awk '{print $3}' | grep -E '^(pmm_|paging_|page_impl_)' >&2
                    exit 1
                fi
                ;;
        esac
    done

    # 2c. Acyclic subsystem dependency rules.
    case "$tu" in
        krnl/cpu/*|krnl/mem/*|krnl/paging/*|krnl/diag/diag.cpp)
            if printf '%s\n' "$deps" | grep -Eq '^(include/krnl/dev\.hpp|krnl/devices/)'; then
                echo "FAIL: $tu violates acyclic rule by depending on dev" >&2
                exit 1
            fi
            ;;
    esac

    # 2d. Entry-point & core subsystem hygiene (no internal header penetration, no guest/experiment macros).
    case "$tu" in
        krnl/boot/main.cpp)
            if printf '%s\n' "$deps" | grep -Eq '^(krnl/acpi/acpi\.hpp|krnl/devices/internal\.hpp|include/syle/hv\.h)$'; then
                echo "FAIL: krnl/boot/main.cpp penetrates forbidden internal/hv header" >&2
                exit 1
            fi
            if grep -Eq 'SYLE_WINDOWS_GUEST|SYLE_DOMAIN_PROBE|SYLE_NESTED_VMX|SYLE_UEFI_ROM_EMBEDDED' "$p"; then
                echo "FAIL: krnl/boot/main.cpp contains guest-OS or experiment macro" >&2
                exit 1
            fi
            # Also verify firmware-managed compilation profile stays clean and decoupled.
            fw_defs="-DSYLE_KERNEL -DSYLE_FIRMWARE_MANAGED -DSYLE_FIRMWARE_PROBE -DSYLE_FIRMWARE_DISK -DSYLE_FIRMWARE_GRAPHICS"
            raw_fw_deps="$($CXX -std=c++20 $fw_defs -I"$ROOT/include" -MM "$p")"
            fw_deps="$(normalize_mm_deps "$raw_fw_deps")"
            if printf '%s\n' "$fw_deps" | grep -Eq '^(hvpp/|hv/|include/hv/|vmm/|krnl/hv_host_|krnl/vmm/|krnl/acpi/acpi\.hpp|krnl/devices/internal\.hpp|include/syle/hv\.h)$'; then
                echo "FAIL: krnl/boot/main.cpp (firmware-managed) has forbidden dependency" >&2
                exit 1
            fi
            $CXX $FS_CXX_FLAGS -O2 $fw_defs -I"$ROOT/include" -c "$p" -o "$TMP/main_fw_managed.o"
            check_obj_clean "$TMP/main_fw_managed.o" "krnl/boot/main.cpp (-O2, firmware-managed)"
            ;;
        krnl/user/ring3.cpp)
            if printf '%s\n' "$deps" | grep -Eq '^include/syle/hv\.h$'; then
                echo "FAIL: krnl/user/ring3.cpp still depends on include/syle/hv.h" >&2
                exit 1
            fi
            if grep -Eq 'SYLE_WINDOWS_GUEST|SYLE_DOMAIN_PROBE|SYLE_NESTED_VMX|SYLE_UEFI_ROM_EMBEDDED|hv_management_call|hv_enable|firmware_managed_host_start' "$p"; then
                echo "FAIL: krnl/user/ring3.cpp contains forbidden guest macro or legacy hv glue" >&2
                exit 1
            fi
            r3_defs="-DSYLE_KERNEL -DSYLE_FIRMWARE_MANAGED -DSYLE_HOST_UART_INPUT"
            $CXX $FS_CXX_FLAGS -O2 $r3_defs -I"$ROOT/include" -c "$p" -o "$TMP/ring3_fw_managed.o"
            check_obj_clean "$TMP/ring3_fw_managed.o" "krnl/user/ring3.cpp (-O2, firmware-managed)"
            ;;
        krnl/acpi/*|krnl/cpu/*|krnl/mem/*|krnl/paging/*|krnl/devices/dev.cpp|krnl/devices/pci/*|krnl/diag/*)
            if grep -Eq 'SYLE_WINDOWS_GUEST|SYLE_DOMAIN_PROBE|SYLE_NESTED_VMX|SYLE_UEFI_ROM_EMBEDDED' "$p"; then
                echo "FAIL: $tu contains guest-OS or experiment macro" >&2
                exit 1
            fi
            ;;
    esac
done < "$TU_LIST"

# 3. ASan + UBSan runtime unit tests for acpi, cpu, mem, diag, and dev.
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

echo "PASS krnl_subsystems: 5 headers + $TU_COUNT/all krnl production TUs freestanding (-O1/-O2, -DSYLE_KERNEL), zero hv/hvpp/vmm/hv_host_* deps, acyclic deps, entry hygiene, runtime unit tests"
