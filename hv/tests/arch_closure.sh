#!/bin/sh
# Requires: POSIX sh, gcc/g++ (-MM, C11, C++20), binutils (readelf, nm), python3, grep.
# Requires a clean compiler include environment (CPATH, C_INCLUDE_PATH, CPLUS_INCLUDE_PATH unset or empty).
# Supported checkout root & prerequisite paths: must not contain Make-special chars (whitespace, #, $, :, \).
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)

tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

# Usage: assert_grep_no_match <fail_msg> <grep_args...>
# Succeeds ONLY when grep exits 1 (no match). Fails closed on 0 (match) or >=2 (execution error).
assert_grep_no_match() {
    fail_msg=$1
    shift
    rc=0
    grep "$@" >/dev/null 2>&1 || rc=$?
    if [ "$rc" -eq 0 ]; then
        echo "FAIL: $fail_msg" >&2
        exit 1
    elif [ "$rc" -ne 1 ]; then
        echo "FAIL: grep execution error (rc=$rc) while checking: $fail_msg" >&2
        exit 1
    fi
}

# Usage: check_obj_zero_data <readelf_ws_file> <label>
# Fails if any writable .data or .data.* section (excluding .data.rel.ro*) has non-zero size.
check_obj_zero_data() {
    sec_file=$1
    label=$2
    python3 - "$sec_file" "$label" << 'PYEOF'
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
}

assert_grep_no_match 'physical PCI operations leaked into HV' -rEw \
    'pci_bdf|pci_cfg_ops|iommu_ops|host_irq_ops|pci_bar_info|bind_iommu' "$root/include/hv" "$root/hvpp/hv"

assert_grep_no_match \
    'guest OS macro leaked into hvpp/, include/hv/, or include/syle/' \
    -rnEw 'SYLE_WINDOWS_GUEST|SYLE_LINUX_GUEST|SYLE_M2_WINDOWS|SYLE_M2_LINUX|SYLE_WINDOWS_RAM_4G' \
    "$root/hvpp" "$root/include/hv" "$root/include/syle"

assert_grep_no_match \
    'hv/CMakeLists.txt must not link syle_hv directly to syle_machine (use syle_hv_machine)' \
    -nEw 'syle_machine' "$root/hv/CMakeLists.txt"

if ! grep -qEw 'target_link_libraries[[:space:]]*\([[:space:]]*syle_hv[[:space:]]+PRIVATE[[:space:]]+syle_hv_machine[[:space:]]*\)' "$root/hv/CMakeLists.txt"; then
    echo "FAIL: hv/CMakeLists.txt must link syle_hv PRIVATE syle_hv_machine" >&2
    exit 1
fi

# Usage: run_mm_deps <expected_repo_rel> <wrapper_abs_or_empty> <compiler_cmd...>
# Run a `-MM` dependency command without hiding compiler exit status in a pipe,
# validate a single Make dependency rule, fail closed on Make-special path forms or
# non-file/unresolved/out-of-root prerequisites, allow only the exact wrapper for that
# invocation, and require the normalized target itself to be present.
run_mm_deps() {
    expected_rel=$1
    wrapper_path=$2
    shift 2
    raw_deps=$("$@")
    python3 - "$root" "$expected_rel" "$wrapper_path" "$raw_deps" << 'PYEOF'
import os, sys

bad_chars = set(" \t\n\r#$:\\")
root_arg = sys.argv[1]
expected_rel = sys.argv[2]
wrapper_arg = sys.argv[3]
raw_deps = sys.argv[4]

if any(ch in bad_chars for ch in root_arg):
    sys.stderr.write("FAIL: unsupported checkout root containing Make-special characters\n")
    sys.exit(1)
root = os.path.realpath(root_arg)

expected_abs = os.path.realpath(os.path.join(root, expected_rel))
if not os.path.isfile(expected_abs) or not expected_abs.startswith(root + "/"):
    sys.stderr.write(f"FAIL: invalid expected target path: {expected_rel}\n")
    sys.exit(1)
expected_norm_rel = expected_abs[len(root) + 1:]

wrapper_real = ""
if wrapper_arg:
    if any(ch in bad_chars for ch in wrapper_arg):
        sys.stderr.write("FAIL: unsupported wrapper path containing Make-special characters\n")
        sys.exit(1)
    if not os.path.isfile(wrapper_arg):
        sys.stderr.write(f"FAIL: wrapper file does not exist: {wrapper_arg}\n")
        sys.exit(1)
    wrapper_real = os.path.realpath(wrapper_arg)

joined = raw_deps.replace("\\\r\n", " ").replace("\\\n", " ").strip()
if not joined or "\n" in joined or "\r" in joined:
    sys.stderr.write("FAIL: invalid -MM output (expected a single dependency rule)\n")
    sys.exit(1)

parts = joined.split(":")
if len(parts) != 2 or len(parts[0].split()) != 1:
    sys.stderr.write("FAIL: invalid -MM output (expected single 'target: prereqs' rule)\n")
    sys.exit(1)

tokens = parts[1].split()
if not tokens:
    sys.stderr.write("FAIL: empty -MM dependency list\n")
    sys.exit(1)

out_rels = []
for tok in tokens:
    if any(ch in bad_chars for ch in tok):
        sys.stderr.write(f"FAIL: unsupported Make-special character in -MM dependency: {tok}\n")
        sys.exit(1)
    cand = tok if os.path.isabs(tok) else os.path.join(os.getcwd(), tok)
    if not os.path.isfile(cand):
        sys.stderr.write(f"FAIL: unresolved or non-file -MM dependency path: {tok}\n")
        sys.exit(1)
    norm = os.path.realpath(cand)
    if wrapper_real and norm == wrapper_real:
        continue
    if norm.startswith(root + "/"):
        out_rels.append(norm[len(root) + 1:])
    else:
        sys.stderr.write(f"FAIL: -MM dependency escapes checkout root: {norm}\n")
        sys.exit(1)

if expected_norm_rel not in out_rels:
    sys.stderr.write(f"FAIL: requested target missing from -MM prerequisites: {expected_norm_rel}\n")
    sys.exit(1)

for rel in out_rels:
    print(rel)
PYEOF
}

# Also test HV consumers against the primary include root alone.
sh "$root/hv/tests/hv_public_headers.sh"

# 1. Retired legacy directories/files must not exist.
for forbidden in \
    hvpp/hv/abi hvpp/hv/host hvpp/hv/hvcpu.cpp hv/runtime hv/experiments hv/core \
    hvpp/hv/vmx/nested/vmx_nested_glue.cpp hvpp/hv/vmx/nested/vmx_nested_types.h \
    hvpp/hv/vmx/nested/l2_config.hpp \
    hvpp/vm/ap_instruction_route.h hvpp/vm/bsp_clock.h hvpp/vm/entry_adapters.h \
    hvpp/vm/firmware_routes.def hvpp/vm/l1_latency_monitor.cpp hvpp/vm/l1_latency_monitor.h \
    hvpp/vm/devices/linux_port80.h \
    hvpp/vm/exception_handler.h hvpp/vm/exception_handler.cpp \
    hvpp/vm/devices/legacy_runtime.h hvpp/vm/devices/ramfb_config.h \
    hvpp/vm/devices/pic/pic04_runtime.h hvpp/vm/devices/pit/channel2.h \
    hvpp/vm/devices/virtio_blk/work.h hvpp/vm/vcpu/instructions.h \
    hvpp/vm/vcpu/irq_router.hpp hvpp/vm/devices/uart/runtime_internal.h \
    hvpp/vm/devices/ps2.h hvpp/vm/devices/ps2_aux.h \
    hvpp/vm/devices/ps2_controller.h hvpp/vm/devices/ps2_runtime.h \
    hvpp/vm/devices/pic/masked.h hvpp/vm/devices/pic/masked.cpp \
    hvpp/vm/devices/pic/master.h hvpp/vm/devices/pic/master.cpp \
    hvpp/vm/devices/pic/pic_master_04_glue.h hvpp/vm/devices/pic/pic_master_04_glue.cpp \
    hvpp/vm/devices/virtio_blk/rw_backend.h hvpp/vm/devices/virtio_blk/rw_backend.cpp \
    hvpp/vm/devices/virtio_blk/rw_transport.h hvpp/vm/devices/virtio_blk/rw_transport.cpp \
    hvpp/vm/devices/legacy_isa.h hvpp/vm/devices/legacy_isa.cpp \
    hvpp/vm/external_irq.h hvpp/vm/external_irq.cpp \
    hvpp/vm/guest_wait.h hvpp/vm/guest_wait.cpp \
    hvpp/vm/vcpu/events.h hvpp/vm/vcpu/events.cpp \
    hvpp/vm/vcpu/exc_unit.hpp hvpp/vm/vcpu/idle_pol.hpp \
    hvpp/vm/vcpu/cpu_commit.h hvpp/vm/vcpu/microcode_model.h \
    hvpp/vm/devices/pic/pic.h hvpp/vm/devices/pic/pic.cpp \
    hvpp/vm/devices/pit/channel0.h hvpp/vm/devices/pit/channel0.cpp \
    hvpp/vm/devices/isa_bus.h hvpp/vm/devices/isa_bus.cpp \
    hvpp/vm/devices/virtio_blk/rw_blk.h hvpp/vm/devices/virtio_blk/rw_blk.cpp \
    hvpp/vm/devices/port80.h hvpp/vm/devices/pci_pt_access.h hvpp/vm/devices/pci_serial.h \
    hvpp/vm/vm_profile.h hvpp/vm/vm_profile.hpp \
    hvpp/vm/legacy_disk_runtime.h hvpp/vm/uefi_control_state.h \
    hvpp/vm/vcpu/cpu_commit.cpp hvpp/vm/vcpu/firmware_gp_history.h \
    hvpp/vm/vcpu/irq_router.cpp hvpp/vm/vcpu/microcode_model.cpp \
    hvpp/vm/vcpu/policy.cpp hvpp/vm/vmem/instruction_fetch.h \
    hvpp/vm/vmem/vmem_ad.hpp hvpp/vm/devices/disk_exit_adapter.h \
    hvpp/vm/devices/fwcfg_state.h hvpp/vm/devices/legacy_adapters.h \
    hvpp/vm/devices/legacy_dispatch.h hvpp/vm/devices/pic/pic04_runtime.cpp \
    hvpp/vm/devices/pio_adapters.h hvpp/vm/devices/pio_router.h hvpp/vm/devices/pit/channel2.cpp \
    hvpp/vm/devices/retiring_io.h hvpp/vm/devices/rtc.h \
    hvpp/vm/devices/virtio_blk/access.h hvpp/vm/devices/virtio_blk/work.cpp \
    hvpp/mach/umach.hpp hvpp/mach/umach.cpp hvpp/mach/mach.hpp hvpp/mach/mach.cpp \
    hvpp/vm/guest_control.cpp; do
    if [ -e "$root/$forbidden" ]; then
        echo "FAIL: retired legacy path still exists: $forbidden" >&2
        exit 1
    fi
done

assert_grep_no_match \
    "hvpp/vm/vm.hpp must not retain friend class machine" \
    -qE '\bfriend[[:space:]]+class[[:space:]]+machine\b' "$root/hvpp/vm/vm.hpp"

# 2. Zero code references to retired hv/abi/, hv/host/, or old ../../../hv/ from hvpp/hv/.
assert_grep_no_match \
    "found forbidden reference to retired hv/abi/ or hv/host/" \
    -rnE '(hv/abi/|hv/host/)' "$root/hvpp" "$root/hv" "$root/krnl" \
    --exclude-dir=docs --exclude=README.md --exclude=arch_closure.sh
assert_grep_no_match \
    "hvpp/hv/ must be self-contained with zero includes to old hv/" \
    -rnE '#include[[:space:]]+"\.\./\.\./\.\./hv/' "$root/hvpp/hv"

# 2b. Public and private HV headers/sources must never reference upper VM/VMM types or macros.
assert_grep_no_match \
    "include/hv/ or hvpp/hv/ references forbidden upper-layer VM/VMM symbols" \
    -rnE '\bclass[[:space:]]+vm\b|\bhv_instance_resources\b|\bhv_instance_service\b|\bSYLE_HV_EQUARANTINED\b' \
    "$root/include/hv" "$root/hvpp/hv"

# 3. Strict unidirectional DAG: hvpp/hv/ must never include vm/, vmm/, mach/, or krnl/.
assert_grep_no_match \
    "upward dependency found in hvpp/hv/" \
    -rnE '#include[[:space:]]+[<"].*(\.\./(vm|vmm|mach)/|krnl/)' "$root/hvpp/hv"

# 3b. Strict transitive #include boundary under SYLE_KERNEL (including SMP + Nested):
# hvpp/mach/ must not contain legacy umach_* splits, and top-level vmm/ must not exist.
for extra in "$root"/hvpp/mach/umach_*; do
    if [ -e "$extra" ]; then
        echo "FAIL: forbidden extra mach runtime file exists: $extra" >&2
        exit 1
    fi
done
if [ -e "$root/vmm" ]; then
    echo "FAIL: forbidden top-level vmm/ directory exists" >&2
    exit 1
fi

# Build checked manifests (no pipe-masked failures, no word-splitting/globbing):
# - vm_tus.manifest: all VM production TUs parsed from hvpp/CMakeLists.txt (must match disk hvpp/vm/**/*.cpp)
# - vm_hdrs.manifest: all VM headers auto-enumerated from hvpp/vm/**/*.{h,hpp}
# - hv_cpp.manifest: all core hvpp/hv/**/*.cpp TUs (must be non-empty)
# - hv_asm.manifest: all core hvpp/hv/**/*.S assembly files (must be non-empty)
# - fs_cxx.manifest: full freestanding C++20 TU list (hv_cpp + vmm/support + all VM TUs)
python3 - "$root" "$tmp" << 'PYEOF'
import os, re, sys

root = sys.argv[1]
tmp = sys.argv[2]

cmake_path = os.path.join(root, "hvpp", "CMakeLists.txt")
if not os.path.isfile(cmake_path):
    sys.stderr.write(f"FAIL: missing {cmake_path}\n")
    sys.exit(1)

vm_pat = re.compile(r'^\s*\$\{CMAKE_CURRENT_SOURCE_DIR\}/(vm/.*\.cpp)\s*$')
vm_tus = []
with open(cmake_path, "r", encoding="utf-8") as fh:
    for line in fh:
        m = vm_pat.match(line)
        if m:
            rel = m.group(1)
            if "\n" in rel or "\r" in rel:
                sys.stderr.write(f"FAIL: invalid newline in VM TU path: {rel!r}\n")
                sys.exit(1)
            full = os.path.join(root, "hvpp", rel)
            if not os.path.isfile(full):
                sys.stderr.write(f"FAIL: VM TU listed in CMakeLists.txt does not exist: {rel}\n")
                sys.exit(1)
            vm_tus.append(rel)

if len(vm_tus) != len(set(vm_tus)):
    sys.stderr.write("FAIL: duplicate VM TU entries in hvpp/CMakeLists.txt\n")
    sys.exit(1)

vm_dir = os.path.join(root, "hvpp", "vm")
if not os.path.isdir(vm_dir):
    sys.stderr.write(f"FAIL: missing VM directory: {vm_dir}\n")
    sys.exit(1)

def on_walk_error(err):
    raise err

vm_disk_tus = []
vm_hdrs = []
try:
    for dirpath, dirnames, filenames in os.walk(vm_dir, onerror=on_walk_error, followlinks=False):
        dirnames.sort()
        filenames.sort()
        for name in filenames:
            full = os.path.join(dirpath, name)
            if "\n" in full or "\r" in full:
                sys.stderr.write(f"FAIL: unsupported newline in VM path: {full!r}\n")
                sys.exit(1)
            if not os.path.isfile(full):
                continue
            if name.endswith(".cpp"):
                vm_disk_tus.append(os.path.relpath(full, os.path.join(root, "hvpp")))
            elif name.endswith(".h") or name.endswith(".hpp"):
                vm_hdrs.append(os.path.relpath(full, root))
except OSError as exc:
    sys.stderr.write(f"FAIL: failed to enumerate {vm_dir}: {exc}\n")
    sys.exit(1)

vm_disk_tus.sort()
vm_hdrs.sort()
if not vm_disk_tus:
    sys.stderr.write("FAIL: VM C++ enumeration is unexpectedly empty\n")
    sys.exit(1)
if not vm_hdrs:
    sys.stderr.write("FAIL: VM header enumeration is unexpectedly empty\n")
    sys.exit(1)

missing_in_cmake = sorted(set(vm_disk_tus) - set(vm_tus))
extra_in_cmake = sorted(set(vm_tus) - set(vm_disk_tus))
if missing_in_cmake or extra_in_cmake:
    sys.stderr.write("FAIL: hvpp/CMakeLists.txt VM TU list does not match hvpp/vm/**/*.cpp on disk\n")
    if missing_in_cmake:
        sys.stderr.write(f"  missing from hvpp/CMakeLists.txt: {', '.join(missing_in_cmake)}\n")
    if extra_in_cmake:
        sys.stderr.write(f"  extra in hvpp/CMakeLists.txt: {', '.join(extra_in_cmake)}\n")
    sys.exit(1)

hv_dir = os.path.join(root, "hvpp", "hv")
if not os.path.isdir(hv_dir):
    sys.stderr.write(f"FAIL: missing core HV directory: {hv_dir}\n")
    sys.exit(1)

hv_cpp = []
hv_asm = []
try:
    for dirpath, dirnames, filenames in os.walk(hv_dir, onerror=on_walk_error, followlinks=False):
        dirnames.sort()
        filenames.sort()
        for name in filenames:
            full = os.path.join(dirpath, name)
            if "\n" in full or "\r" in full:
                sys.stderr.write(f"FAIL: unsupported newline in HV path: {full!r}\n")
                sys.exit(1)
            if not os.path.isfile(full):
                continue
            if name.endswith(".cpp"):
                hv_cpp.append(full)
            elif name.endswith(".S"):
                hv_asm.append(full)
except OSError as exc:
    sys.stderr.write(f"FAIL: failed to enumerate {hv_dir}: {exc}\n")
    sys.exit(1)

hv_cpp.sort()
hv_asm.sort()
if not hv_cpp:
    sys.stderr.write("FAIL: core HV C++ enumeration is unexpectedly empty\n")
    sys.exit(1)
if not hv_asm:
    sys.stderr.write("FAIL: core HV assembly enumeration is unexpectedly empty\n")
    sys.exit(1)

explicit_cxx = [
    os.path.join(root, "hvpp", "vmm", "quota.cpp"),
    os.path.join(root, "hvpp", "vmm", "admit.cpp"),
    os.path.join(root, "hvpp", "vmm", "assembly.cpp"),
    os.path.join(root, "hvpp", "vmm.cpp"),
    os.path.join(root, "hvpp", "vmm_memory.cpp"),
    os.path.join(root, "hvpp", "support", "compact_trace.cpp"),
    os.path.join(root, "hvpp", "support", "diag.cpp"),
]
for p in explicit_cxx:
    if not os.path.isfile(p):
        sys.stderr.write(f"FAIL: required freestanding TU missing: {p}\n")
        sys.exit(1)

fs_cxx = hv_cpp + explicit_cxx + [os.path.join(root, "hvpp", rel) for rel in vm_tus]

def write_manifest(path, items):
    with open(path, "w", encoding="utf-8", newline="\n") as fh:
        for item in items:
            fh.write(item + "\n")

write_manifest(os.path.join(tmp, "vm_tus.manifest"), vm_tus)
write_manifest(os.path.join(tmp, "vm_hdrs.manifest"), vm_hdrs)
write_manifest(os.path.join(tmp, "hv_cpp.manifest"), hv_cpp)
write_manifest(os.path.join(tmp, "hv_asm.manifest"), hv_asm)
write_manifest(os.path.join(tmp, "fs_cxx.manifest"), fs_cxx)
PYEOF

deps_out="$tmp/deps.out"

# Core HV layer TUs (all hvpp/hv/**/*.cpp) must have ZERO direct or transitive
# dependency on hvpp/vm/, hvpp/vmm*, hvpp/mach/, vmm/, or krnl/.
HV_FORBIDDEN_DEP_RE='^(hvpp/vm/|hvpp/vmm([_/.]|$)|hvpp/mach/|vmm/|krnl/)'
while IFS= read -r f; do
    rel_f=${f#"$root/"}
    for defs in "-DSYLE_KERNEL" "-DSYLE_KERNEL -DSYLE_NESTED_VMX"; do
        run_mm_deps "$rel_f" "" ${CXX:-g++} -std=c++20 -MM $defs -I"$root/include" -I"$root/hv" -I"$root/hvpp" "$f" > "$deps_out"
        assert_grep_no_match \
            "$rel_f has forbidden direct or transitive dependency under ($defs)" \
            -qE "$HV_FORBIDDEN_DEP_RE" "$deps_out"
    done
done < "$tmp/hv_cpp.manifest"

# Support layer TUs must have ZERO direct or transitive dependency on
# hvpp/hv/, hvpp/vm/, hvpp/vmm*, hvpp/mach/, vmm/, or krnl/.
SUPPORT_FORBIDDEN_DEP_RE='^(hvpp/hv/|hvpp/vm/|hvpp/vmm([_/.]|$)|hvpp/mach/|vmm/|krnl/)'
for f in "$root/hvpp/support/compact_trace.cpp" "$root/hvpp/support/diag.cpp"; do
    rel_f=${f#"$root/"}
    for defs in "-DSYLE_KERNEL" "-DSYLE_KERNEL -DSYLE_NESTED_VMX"; do
        run_mm_deps "$rel_f" "" ${CXX:-g++} -std=c++20 -MM $defs -I"$root/include" -I"$root/hv" -I"$root/hvpp" "$f" > "$deps_out"
        assert_grep_no_match \
            "$rel_f has forbidden direct or transitive dependency under ($defs)" \
            -qE "$SUPPORT_FORBIDDEN_DEP_RE" "$deps_out"
    done
done

# Physical workers and PCI hardware are kernel resources. Keep the duplicate
# dispatch loop and the previous HV hardware wrapper out of the live tree.
for retired in krnl/hv_ap_request.hpp hvpp/hv/hvdev.hpp hvpp/hv/hvdev.cpp; do
    test ! -e "$root/$retired" || { echo "retired file: $retired" >&2; exit 1; }
done
assert_grep_no_match 'Host Glue must dispatch through CPU workers' \
    -qE 'krnl_ap_worker_entry|\.prepare_aps\(|\bcall_state\b|\bap_worker_slot\b' \
    "$root/hvpp/mach/host_smp.cpp" "$root/hvpp/mach/host_mach.cpp" "$root/hvpp/mach/host_runtime.hpp"
for f in "$root"/krnl/cpu/*; do
    case "${f##*/}" in
        README.md|*.hpp|*.S) continue ;;
        *.cpp) ;;
        *) echo "Unexpected physical CPU file: $f" >&2; exit 1 ;;
    esac
    unit=${f#"$root/"}
    run_mm_deps "$unit" "" ${CXX:-g++} -std=c++20 -MM -DSYLE_KERNEL -I"$root/include" -I"$root/hvpp" "$f" > "$deps_out"
    assert_grep_no_match "$unit depends on private virtualization or guest policy" \
        -qE '^(hvpp/|hv/|include/hv/|vmm/|krnl/hv_host_|krnl/vmm/|experiments/|krnl/tests/)' "$deps_out"
    printf '%s\n' "$f" >> "$tmp/fs_cxx.manifest"
done
for unit in devices/pci/function devices/pci/dma devices/pci/interrupts devices/pci/reset devices/pci/diagnostics; do
    f="$root/krnl/$unit.cpp"
    run_mm_deps "krnl/$unit.cpp" "" ${CXX:-g++} -std=c++20 -MM -DSYLE_KERNEL -I"$root/include" -I"$root/hvpp" "$f" > "$deps_out"
    assert_grep_no_match "$unit depends on private virtualization or guest policy" \
        -qE '^(hvpp/|hv/|include/hv/|vmm/|krnl/hv_host_|krnl/vmm/)' "$deps_out"
    printf '%s\n' "$f" >> "$tmp/fs_cxx.manifest"
done

# VMM layer TUs must have ZERO direct or transitive dependency on krnl/ internals,
# hvpp/hv/(vmx|svm)/, or hvpp/mach/. Public include/krnl/*.hpp headers are allowed.
for f in "$root/hvpp/vmm/quota.cpp" "$root/hvpp/vmm/admit.cpp" "$root/hvpp/vmm/assembly.cpp" \
         "$root/hvpp/vmm.cpp" "$root/hvpp/vmm_memory.cpp"; do
    rel_f=${f#"$root/"}
    run_mm_deps "$rel_f" "" ${CXX:-g++} -std=c++20 -MM -DSYLE_KERNEL -DSYLE_NESTED_VMX -I"$root/include" -I"$root/hv" -I"$root/hvpp" "$f" > "$deps_out"
    assert_grep_no_match \
        "$f has forbidden direct or transitive dependency on krnl/, hv/(vmx|svm)/, or hvpp/mach/" \
        -qE '^(krnl/|hvpp/hv/(vmx|svm)/|hvpp/mach/)' "$deps_out"
done

# Non-VMX host bridge TUs must have ZERO direct or transitive dependency on hv/vmx/* or hv/svm/*.
for f in "$root/hvpp/mach/host_smp.cpp" "$root/hvpp/mach/host_mem.cpp" \
         "$root/hvpp/mach/host_devs.cpp" "$root/hvpp/mach/host_pci_vtd.cpp"; do
    rel_f=${f#"$root/"}
    run_mm_deps "$rel_f" "" ${CXX:-g++} -std=c++20 -MM -DSYLE_KERNEL -DSYLE_NESTED_VMX -I"$root/include" -I"$root/hv" -I"$root/hvpp" "$f" > "$deps_out"
    assert_grep_no_match \
        "$f has forbidden direct or transitive dependency on hv/vmx/ or hv/svm/ under SYLE_KERNEL" \
        -qE '^hvpp/hv/(vmx|svm)/' "$deps_out"
done

# All VM production TUs must have ZERO direct or transitive dependency on
# private hvpp/hv/*, hvpp/vmm*, hvpp/mach/*, or krnl/*. Public HV
# includes resolve under include/hv/, outside the private implementation.
VM_FORBIDDEN_DEP_RE='^(hvpp/hv/|hvpp/vmm([_/.]|$)|hvpp/mach/|vmm/|krnl/)'
while IFS= read -r rel; do
    f="$root/hvpp/$rel"
    for defs in "-DSYLE_KERNEL" "-DSYLE_KERNEL -DSYLE_NESTED_VMX"; do
        run_mm_deps "hvpp/$rel" "" ${CXX:-g++} -std=c++20 -MM $defs -I"$root/include" -I"$root/hv" -I"$root/hvpp" "$f" > "$deps_out"
        assert_grep_no_match \
            "$f has forbidden direct or transitive dependency under ($defs)" \
            -qE "$VM_FORBIDDEN_DEP_RE" "$deps_out"
    done
done < "$tmp/vm_tus.manifest"

# The VM-side nested owner was retired. Keep the checked manifest explicit and
# reject resurrection of that architecture implementation in VM.
test ! -e "$root/hvpp/vm/nested/orchestrator.hpp"
test ! -e "$root/hvpp/vm/nested/orchestrator.cpp"
# C11 public VM headers must remain C11-compatible; ALL hvpp/vm/**/*.{h,hpp}
# headers are auto-enumerated into vm_hdrs.manifest for C++20 -MM and syntax checks.
VM_FROZEN_C_HEADERS="
hvpp/vm/devices/acpi_tables.h
hvpp/vm/devices/firmware_fwcfg.h
hvpp/vm/devices/pci_pt_mapping.h
hvpp/vm/devices/uart/model.h
hvpp/vm/devices/virtio_blk/transport.h
"

for h in $VM_FROZEN_C_HEADERS; do
    printf '#include "%s"\n' "$h" > "$tmp/hdr.c"
    run_mm_deps "$h" "$tmp/hdr.c" ${CC:-gcc} -std=c11 -MM -DSYLE_KERNEL -I"$root/include" -I"$root/hv" -I"$root/hvpp" -I"$root" "$tmp/hdr.c" > "$deps_out"
    assert_grep_no_match \
        "C11 frozen VM header $h has forbidden transitive dependency" \
        -qE "$VM_FORBIDDEN_DEP_RE" "$deps_out"
done
while IFS= read -r h; do
    printf '#include "%s"\n' "$h" > "$tmp/hdr.cpp"
    for defs in "-DSYLE_KERNEL" "-DSYLE_KERNEL -DSYLE_NESTED_VMX"; do
        run_mm_deps "$h" "$tmp/hdr.cpp" ${CXX:-g++} -std=c++20 -MM $defs -I"$root/include" -I"$root/hv" -I"$root/hvpp" -I"$root" "$tmp/hdr.cpp" > "$deps_out"
        assert_grep_no_match \
            "C++20 VM header $h has forbidden transitive dependency under ($defs)" \
            -qE "$VM_FORBIDDEN_DEP_RE" "$deps_out"
    done
done < "$tmp/vm_hdrs.manifest"

# 3c. Forward-compile compatibility check (SEPARATE from VM reverse-dep ban):
# Verify standalone freestanding compilation of all VM headers and upper-layer
# host/test callers (hvpp/mach/host_runtime.hpp legitimately includes mach/vmm).
CFLAGS_FS="-std=c11 -ffreestanding -mno-red-zone -mgeneral-regs-only -fno-pic -fno-pie -Wall -Wextra -Werror"
FLAGS="-std=c++20 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only -fno-pic -fno-pie -Wall -Wextra -Werror -O2"

for h in $VM_FROZEN_C_HEADERS; do
    printf '#include "%s"\n' "$h" > "$tmp/hdr.c"
    ${CC:-gcc} $CFLAGS_FS -I"$root/include" -I"$root/hv" -I"$root/hvpp" -I"$root" -fsyntax-only "$tmp/hdr.c"
done
while IFS= read -r h; do
    printf '#include "%s"\n' "$h" > "$tmp/hdr.cpp"
    ${CXX:-g++} $FLAGS -I"$root/include" -I"$root/hv" -I"$root/hvpp" -I"$root" -fsyntax-only "$tmp/hdr.cpp"
done < "$tmp/vm_hdrs.manifest"

printf '#include "hvpp/mach/host_runtime.hpp"\n' > "$tmp/host_rt.cpp"
${CXX:-g++} $FLAGS -I"$root/include" -I"$root/hv" -I"$root/hvpp" -I"$root/krnl" -I"$root" -fsyntax-only "$tmp/host_rt.cpp"
${CXX:-g++} $FLAGS -DSYLE_KERNEL -I"$root/include" -I"$root/hv" -I"$root/hvpp" -I"$root/krnl" -I"$root" -fsyntax-only "$tmp/host_rt.cpp"
${CXX:-g++} $FLAGS -DSYLE_KERNEL -DSYLE_NESTED_VMX -I"$root/include" -I"$root/hv" -I"$root/hvpp" -I"$root/krnl" -I"$root" -fsyntax-only "$tmp/host_rt.cpp"

# 3d. hvpp/mach/host_* bridge TUs: freestanding compile (-O1/-O2, -DSYLE_KERNEL), clean objects,
# zero acpi_rsdp, zero legacy host singletons, zero host_mach .data bloat, and zero penetration
# into krnl/*/internal.hpp or low-level krnl internals.
for f in "$root"/hvpp/mach/host_*; do
    assert_grep_no_match "$f still references acpi_rsdp" -qE '\bacpi_rsdp\b' "$f"
    assert_grep_no_match "$f still references retired host singleton symbol" \
        -qE '\b(bsp_guest|worker_guest|g_pci_slots|g_pt_pending_irqs|g_root_retry|execution_scope)\b|detail_rt::runtime\(' "$f"
done
HOST_MACH_FLAGS="-std=c++20 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only -Wall -Wextra -Werror"
for host_tu in hvpp/mach/host_boot.cpp hvpp/mach/host_mach.cpp hvpp/mach/host_smp.cpp hvpp/mach/host_mem.cpp hvpp/mach/host_devs.cpp hvpp/mach/host_pci_vtd.cpp hvpp/mach/host_nested.cpp; do
    f="$root/$host_tu"
    extra_defs=""
    if [ "$host_tu" = "hvpp/mach/host_nested.cpp" ]; then
        extra_defs="-DSYLE_NESTED_VMX"
    fi
    for opt in -O1 -O2; do
        out="$tmp/$(printf '%s' "$host_tu" | tr '/' '_')${opt}.o"
        ${CXX:-g++} $HOST_MACH_FLAGS $opt -DSYLE_KERNEL $extra_defs -I"$root/include" -I"$root/hvpp" -c "$f" -o "$out"
        sec_out="$tmp/readelf.out"
        readelf -WS "$out" > "$sec_out"
        assert_grep_no_match \
            "$host_tu ($opt) emitted static constructor/destructor section" \
            -qE '\.(init_array|fini_array|ctors|dtors)' "$sec_out"
        check_obj_zero_data "$sec_out" "$host_tu ($opt)"
        nm_out="$tmp/nm.out"
        nm -u "$out" > "$nm_out"
        assert_grep_no_match \
            "$host_tu ($opt) imported C++ runtime helper" \
            -qE '__cxa|_Unwind|__gxx|_Znwm|_ZdlP' "$nm_out"
    done
    run_mm_deps "$host_tu" "" ${CXX:-g++} -std=c++20 -MM -DSYLE_KERNEL $extra_defs -I"$root/include" -I"$root/hvpp" "$f" > "$deps_out"
    assert_grep_no_match \
        "$host_tu penetrates forbidden krnl internal headers" \
        -qE '^krnl/([^[:space:]]*/internal\.hpp|(acpi|arch|boot|cpu|diag|io|mem|paging|user)/|devices/(platform_policy\.h|virtio_blk/))' "$deps_out"
done

# 3e. VMM freestanding -O1 gate (complements the -O2 gate in step 4).
for vmm_tu in hvpp/vmm/quota.cpp hvpp/vmm/admit.cpp hvpp/vmm/assembly.cpp hvpp/vmm.cpp hvpp/vmm_memory.cpp; do
    f="$root/$vmm_tu"
    out="$tmp/$(printf '%s' "$vmm_tu" | tr '/' '_')_O1.o"
    ${CXX:-g++} $HOST_MACH_FLAGS -O1 -I"$root/include" -I"$root/hv" -I"$root/hvpp" -c "$f" -o "$out"
    sec_out="$tmp/readelf.out"
    readelf -WS "$out" > "$sec_out"
    assert_grep_no_match \
        "$vmm_tu (-O1) emitted static constructor/destructor section" \
        -qE '\.(init_array|fini_array|ctors|dtors)' "$sec_out"
    check_obj_zero_data "$sec_out" "$vmm_tu (-O1)"
    nm_out="$tmp/nm.out"
    nm -u "$out" > "$nm_out"
    assert_grep_no_match \
        "$vmm_tu (-O1) imported C++ runtime helper" \
        -qE '__cxa|_Unwind|__gxx|_Znwm|_ZdlP' "$nm_out"
done

# 4. Freestanding C++20 -O2 gate across checked manifests (core hvpp/hv/ + vmm + vm + support + krnl TUs).
obj_idx=0
while IFS= read -r f; do
    obj_idx=$((obj_idx + 1))
    out="$tmp/cxx_${obj_idx}.o"
    defs=''
    case "$f" in "$root"/krnl/*) defs='-DSYLE_KERNEL';; esac
    ${CXX:-g++} $FLAGS $defs -I"$root/include" -I"$root/hv" -I"$root/hvpp" -c "$f" -o "$out"
    sec_out="$tmp/readelf.out"
    readelf -WS "$out" > "$sec_out"
    assert_grep_no_match \
        "$f emitted static constructor/destructor section" \
        -qE '\.(init_array|fini_array|ctors|dtors)' "$sec_out"
    check_obj_zero_data "$sec_out" "${f#"$root/"}"
    nm_out="$tmp/nm.out"
    nm -u "$out" > "$nm_out"
    assert_grep_no_match \
        "$f imported C++ runtime helper" \
        -qE '__cxa|_Unwind|__gxx|_Znwm|_ZdlP' "$nm_out"
done < "$tmp/fs_cxx.manifest"

asm_idx=0
while IFS= read -r s; do
    asm_idx=$((asm_idx + 1))
    out="$tmp/asm_${asm_idx}.o"
    ${CC:-gcc} -g -fno-pie -c "$s" -o "$out"
done < "$tmp/hv_asm.manifest"

hv_tu_count=$(wc -l < "$tmp/hv_cpp.manifest" | tr -d ' ')
vm_tu_count=$(wc -l < "$tmp/vm_tus.manifest" | tr -d ' ')
vm_hdr_count=$(wc -l < "$tmp/vm_hdrs.manifest" | tr -d ' ')
echo "arch_closure (self-contained $hv_tu_count HV TUs + 2 support TUs + 5 VMM TUs + 7 host bridge TUs + $vm_tu_count VM TUs + $vm_hdr_count VM headers + forward-compile + freestanding O1/O2 + .data==0): PASS"
