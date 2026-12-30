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
    sec_out="$TMP/readelf_clean.out"
    "$READELF" -WS "$obj" > "$sec_out"
    if grep -Eq '\.(init_array|fini_array|ctors|dtors)' "$sec_out"; then
        echo "FAIL: $label emitted forbidden static constructor/destructor sections" >&2
        exit 1
    fi
    python3 - "$sec_out" "$label" <<'PYEOF'
import re, sys

sec_pat = re.compile(r'^\s*\[\s*\d+\]\s+(\.data(?:\.\S*)?)\s+\S+\s+[0-9a-fA-F]+\s+[0-9a-fA-F]+\s+([0-9a-fA-F]+)\b')
label = sys.argv[2]
with open(sys.argv[1], "r", encoding="utf-8") as fh:
    for line in fh:
        m = sec_pat.match(line)
        if not m:
            continue
        name, size_hex = m.group(1), m.group(2)
        if name == ".data.rel.ro" or name.startswith(".data.rel.ro."):
            continue
        size = int(size_hex, 16)
        if size != 0:
            sys.stderr.write(f"FAIL: {label} emitted non-zero {name} section ({size} bytes; expected 0)\n")
            sys.exit(1)
PYEOF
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
for hdr in boot.hpp cpu.hpp mem.hpp dev.hpp diag.hpp user.hpp; do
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
    # krnl/vmm/, krnl/hv_host_*, or any of the 11 deprecated include/syle/host_*.h headers.
    case "$tu" in
        *.cpp)
            raw_deps="$($CXX -std=c++20 -DSYLE_KERNEL -I"$ROOT/include" -MM "$p")"
            ;;
        *.c)
            raw_deps="$($CC -std=c11 -DSYLE_KERNEL -I"$ROOT/include" -MM "$p")"
            ;;
    esac
    deps="$(normalize_mm_deps "$raw_deps")"
    FORBIDDEN_DEP_RE='^(hvpp/|hv/|include/hv/|vmm/|efi/src/|krnl/hv_host_|krnl/vmm/|include/syle/host_(memory|context|debug|console|dma|block|i8042|pointer|log|cpu|interrupt)\.h$)'
    if printf '%s\n' "$deps" | grep -Eq "$FORBIDDEN_DEP_RE"; then
        echo "FAIL: $tu has forbidden direct/transitive dependency:" >&2
        printf '%s\n' "$deps" | grep -E "$FORBIDDEN_DEP_RE" >&2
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
            if grep -Eq 'SYLE_WINDOWS_GUEST|SYLE_DOMAIN_PROBE|SYLE_NESTED_VMX|SYLE_UEFI_ROM_EMBEDDED|SYLE_FIRMWARE_MANAGED|SYLE_FIRMWARE_PROBE|SYLE_FIRMWARE_DISK|SYLE_FIRMWARE_GRAPHICS|SYLE_MANAGED_GUEST|SYLE_EARLY_STORAGE_LOG|SIMPLE_GUEST_PROTOTYPE|LINUX_FIRST_EXIT_RECOVERY|LINUX_CR_RECOVERY|LINUX_PF_RECOVERY|NESTED_WT_PLATFORM_TEST|NESTED_UC_PLATFORM_TEST|CACHE_UC_TEST' "$p"; then
                echo "FAIL: krnl/boot/main.cpp contains forbidden upper-layer profile, guest-OS, or retired experiment macro" >&2
                exit 1
            fi
            if grep -Eq '\b(syle_mach_install|syle_platform_probe|firmware_early_storage|firmware_disk_bind|firmware_display_bind|firmware_probe_run|firmware_crash_log_bind|linux_recovery_pf_probe|linux_recovery_cr_probe|linux_recovery_first_exit|cache_registered_platform_type|cache_registered_platform|cache_uc_probe|simple_guest_bind|simple_guest_succeeded|linux_guest_startup_install)\b' "$p"; then
                echo "FAIL: krnl/boot/main.cpp references forbidden bare upper-layer symbol" >&2
                exit 1
            fi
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

# 2e. Link-time undefined-symbol closure gate across ALL krnl/ production objects (C/C++ -O2 + ASM).
# Verify zero upward references to hvpp, syle_mach_*, firmware_*, syle_platform_probe, linux_*,
# simple_guest_*, cache_*, and allow only explicit linker-script symbols, console bridge, and the
# single upward handoff entry point (krnl_boot_handoff).
ASM_LIST="$TMP/krnl_prod_asm.list"
find "$ROOT/krnl" \
    \( -path "$ROOT/krnl/tests" -o -path "$ROOT/krnl/host-tests" \) -prune -o \
    -name '*.S' -print | sort > "$ASM_LIST"
while IFS= read -r s; do
    rel="${s#"$ROOT/"}"
    if [ "$rel" = "krnl/arch/x86_64/image.S" ]; then
        continue
    fi
    safe_asm="$(printf '%s' "$rel" | tr '/.' '__')"
    $CC -g -fno-pie -c "$s" -o "$TMP/${safe_asm}-O2.o"
done < "$ASM_LIST"

python3 - "$TMP" "$NM" <<'PYEOF'
import glob, os, re, subprocess, sys

tmp_dir = sys.argv[1]
nm_bin = sys.argv[2]

objs = sorted(glob.glob(os.path.join(tmp_dir, "krnl_*-O2.o")))
if len(objs) < 30:
    sys.stderr.write(f"FAIL: expected >=30 krnl production objects for nm -u closure, found {len(objs)}\n")
    sys.exit(1)

defined = set()
undef_by_sym = {}
for obj in objs:
    name = os.path.basename(obj)
    out_def = subprocess.check_output([nm_bin, "-g", "--defined-only", obj], text=True)
    for line in out_def.splitlines():
        parts = line.split()
        if len(parts) >= 3:
            defined.add(parts[2])
    out_u = subprocess.check_output([nm_bin, "-u", obj], text=True)
    for line in out_u.splitlines():
        parts = line.split()
        if len(parts) >= 2:
            sym = parts[-1]
            undef_by_sym.setdefault(sym, []).append(name)

external_undef = sorted(s for s in undef_by_sym if s not in defined)

forbidden_re = re.compile(
    r"(hvpp|syle_mach_|firmware_|syle_platform_probe|linux_|simple_guest_|cache_)",
    re.IGNORECASE,
)
allowlist = {
    # Linker script section boundary symbols (krnl/arch/x86_64/link.ld)
    "__kernel_start",
    "__kernel_end",
    "__text_end",
    "__rodata_start",
    "__rodata_end",
    # PIC/GOT anchor emitted by default toolchain when not passing -fno-pie
    "_GLOBAL_OFFSET_TABLE_",
    # Early boot console binding provided by efi/src/console.c
    "syle_boot_console_bind",
    # Single explicit upward handoff entry point (include/krnl/boot.hpp)
    "krnl_boot_handoff",
}

errors = []
for sym in external_undef:
    if forbidden_re.search(sym):
        errors.append(f"forbidden upper-layer symbol '{sym}' referenced by {', '.join(undef_by_sym[sym])}")
    elif sym not in allowlist:
        errors.append(f"unexpected external symbol '{sym}' referenced by {', '.join(undef_by_sym[sym])}")

if errors:
    sys.stderr.write("FAIL: krnl production object nm -u closure gate failed:\n")
    for err in errors:
        sys.stderr.write(f"  - {err}\n")
    sys.exit(1)
PYEOF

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

echo "PASS krnl_subsystems: 6 headers + $TU_COUNT/all krnl production TUs freestanding (-O1/-O2, -DSYLE_KERNEL), zero hv/hvpp/vmm/hv_host_*/host_*.h deps, nm -u closure, acyclic deps, entry hygiene, runtime unit tests"
