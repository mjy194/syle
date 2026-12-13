#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

# 1. Static 4-layer DAG, Guest-OS-agnostic, retired-glue, and real compiler -MM transitive DAG audit.
python3 - "$root" "${CXX:-g++}" << 'EOF'
import os, re, subprocess, sys

root, cxx = sys.argv[1], sys.argv[2]
hvpp = os.path.join(root, "hvpp")

for retired in (
    os.path.join(hvpp, "memory_binding.hpp"),
    os.path.join(root, "hv", "runtime", "firmware_gp_history.h"),
    os.path.join(root, "hv", "runtime", "firmware_gp_policy.h"),
    os.path.join(hvpp, "mach", "uefi_control_state.h"),
    os.path.join(hvpp, "mach", "mach_ram_adapter.h"),
    os.path.join(hvpp, "mach", "mach_ram_adapter.cpp"),
    os.path.join(hvpp, "pci_pt_policy.cpp"),
    os.path.join(hvpp, "vm", "vmem", "firmware_accessed_cas.cpp"),
    os.path.join(hvpp, "vm", "vmem", "firmware_dirty_cas.cpp"),
    os.path.join(hvpp, "vm", "vmem", "firmware_dirty_transaction.cpp"),
    os.path.join(hvpp, "vm", "vmem", "firmware_mmio_memory.cpp"),
    os.path.join(hvpp, "vm", "vmem", "vmem_regions.cpp"),
    os.path.join(hvpp, "mach", "firmware_memory.cpp"),
    os.path.join(hvpp, "mach", "mach_mem_backing.h"),
    os.path.join(hvpp, "mach", "mach_mem_layout.hpp"),
    os.path.join(hvpp, "vm", "vcpu", "firmware_cpu_profile.cpp"),
    os.path.join(hvpp, "vm", "vcpu", "firmware_active_cpu.cpp"),
    os.path.join(hvpp, "vm", "vcpu", "firmware_active_cpu_de.cpp"),
    os.path.join(hvpp, "vm", "vcpu", "firmware_active_cpu_tsc.cpp"),
    os.path.join(hvpp, "vm", "vcpu", "firmware_boot_invlpg.cpp"),
    os.path.join(hvpp, "vm", "vcpu", "firmware_cpu_mode.cpp"),
    os.path.join(hvpp, "vm", "vcpu", "firmware_cpu_mode_de.cpp"),
    os.path.join(hvpp, "vm", "vcpu", "firmware_debug_read.cpp"),
    os.path.join(hvpp, "vm", "vcpu", "firmware_tsc_read.cpp"),
    os.path.join(hvpp, "vm", "vcpu", "firmware_halt.cpp"),
    os.path.join(hvpp, "vm", "vcpu", "firmware_pause.cpp"),
    os.path.join(hvpp, "vm", "irq", "firmware_timer_100m.cpp"),
    os.path.join(hvpp, "vm", "irq", "firmware_timer_100m_mmio.cpp"),
    os.path.join(hvpp, "vm", "irq", "firmware_timer_div2to1.cpp"),
    os.path.join(hvpp, "vm", "irq", "firmware_timer_irq_owner.cpp"),
    os.path.join(hvpp, "vm", "irq", "firmware_timer_irq_import.cpp"),
    os.path.join(hvpp, "vm", "irq", "firmware_timer_irq_route.cpp"),
    os.path.join(hvpp, "vm", "irq", "firmware_timer_irq_session_import.cpp"),
    os.path.join(hvpp, "vm", "irq", "firmware_irq_receipt.cpp"),
    os.path.join(hvpp, "vm", "irq", "firmware_irq_native_evidence.cpp"),
    os.path.join(hvpp, "vm", "irq", "firmware_preemption_resume.cpp"),
    os.path.join(hvpp, "vm", "irq", "apic_ad_common.hpp"),
    os.path.join(hvpp, "vm", "irq", "firmware_apic_accessed.cpp"),
    os.path.join(hvpp, "vm", "irq", "firmware_apic_accessed_transaction.cpp"),
    os.path.join(hvpp, "vm", "irq", "firmware_apic_svr_dirty.cpp"),
    os.path.join(hvpp, "vm", "irq", "firmware_apic_svr_dirty_transaction.cpp"),
    os.path.join(hvpp, "vm", "irq", "firmware_irq_cr8.cpp"),
    os.path.join(hvpp, "vm", "irq", "firmware_irq_cr8_write.cpp"),
    os.path.join(hvpp, "vm", "irq", "firmware_irq_lvt.cpp"),
    os.path.join(hvpp, "vm", "irq", "firmware_irq_window.cpp"),
    os.path.join(hvpp, "vm", "irq", "firmware_timer_irq_delivery.cpp"),
    os.path.join(hvpp, "vm", "irq", "firmware_timer_session.cpp"),
    os.path.join(hvpp, "vm", "irq", "firmware_apic_transaction.cpp"),
    os.path.join(hvpp, "vm", "devices", "firmware_cpuhp_absent.cpp"),
    os.path.join(hvpp, "vm", "devices", "firmware_port92.cpp"),
    os.path.join(hvpp, "vm", "devices", "firmware_tpm_absent.cpp"),
    os.path.join(hvpp, "vm", "devices", "firmware_platform_id.cpp"),
    os.path.join(hvpp, "vm", "devices", "firmware_pmtimer.cpp"),
    os.path.join(hvpp, "vm", "devices", "firmware_cmos_access.cpp"),
    os.path.join(hvpp, "vm", "devices", "retiring_io.cpp"),
    os.path.join(hvpp, "vm", "devices", "ramfb_config.cpp"),
    os.path.join(hvpp, "vm", "devices", "firmware_vars_dirty_transaction.cpp"),
    os.path.join(hvpp, "vm", "devices", "firmware_code_rom.cpp"),
    os.path.join(hvpp, "vm", "devices", "firmware_cmos_memory.cpp"),
    os.path.join(hvpp, "vm", "devices", "firmware_fwcfg_target.cpp"),
    os.path.join(hvpp, "vm", "irq", "firmware_lint0_quiet.cpp"),
    os.path.join(hvpp, "vmm", "cpu_close.hpp"),
    os.path.join(hvpp, "hv", "host", "host_lane.h"),
):
    assert not os.path.exists(retired), f"RETIRED FILE RESURRECTED: {retired}"

hv_cpps = []
vm_cpps = []
vmm_cpps = []
mach_cpps = []

for dp, _, fns in os.walk(hvpp):
    for fn in sorted(fns):
        if not fn.endswith((".h", ".hpp", ".c", ".cpp", ".inc", ".S")):
            continue
        full = os.path.join(dp, fn)
        rel = os.path.relpath(full, hvpp)
        if rel.startswith(("tests/", "docs/")):
            continue
        if rel.startswith("hv/") and fn.endswith(".cpp") and rel != "hv/host/cache_kvm_native.cpp":
            hv_cpps.append((rel, full))
        elif rel.startswith("vm/") and fn.endswith(".cpp"):
            vm_cpps.append((rel, full))
        elif rel.startswith(("vmm/", "vmm.", "vmm_")) and fn.endswith(".cpp"):
            vmm_cpps.append((rel, full))
        elif rel.startswith("mach/") and fn.endswith(".cpp"):
            mach_cpps.append((rel, full))
        with open(full, encoding="utf-8") as fh:
            for i, line in enumerate(fh, 1):
                assert not re.search(r"\bSYLE_(WINDOWS_GUEST|LINUX_GUEST|M2_WINDOWS|M2_LINUX)\b", line), \
                    f"GUEST OS MACRO: {rel}:{i}"
                m = re.match(r'\s*#include\s+"([^"]+)"', line)
                if not m:
                    continue
                inc = m.group(1)
                resolved = os.path.relpath(os.path.normpath(os.path.join(os.path.dirname(full), inc)), hvpp)
                if rel.startswith("hv/"):
                    assert not resolved.startswith(("vm/", "mach/", "vmm/", "vmm.")), \
                        f"REVERSE DEP (HV->UPPER): {rel}:{i} -> {inc} ({resolved})"
                elif rel.startswith("vm/"):
                    assert not resolved.startswith(("mach/", "vmm/", "vmm.")), \
                        f"REVERSE DEP (VM->UPPER): {rel}:{i} -> {inc} ({resolved})"
                elif rel.startswith(("vmm/", "vmm.", "vmm_")):
                    assert not resolved.startswith("mach/"), \
                        f"REVERSE DEP (VMM->MACH): {rel}:{i} -> {inc} ({resolved})"
                assert not (not rel.startswith("compat/") and "compat/" in inc), f"COMPAT LEAK: {rel}:{i} -> {inc}"
                assert "memory_binding.hpp" not in inc, f"RETIRED GLUE INCLUDE: {rel}:{i} -> {inc}"
                if not rel.startswith("hv/"):
                    assert not resolved.startswith("hv/detail/"), \
                        f"PRIVATE HV DETAIL LEAK: {rel}:{i} -> {inc} ({resolved})"
                    allowed_backend_inject = (
                        rel == "mach/umach.cpp"
                        and resolved == "hv/vmx/vmx_backend.hpp"
                    )
                    if not allowed_backend_inject:
                        assert not resolved.startswith(("hv/vmx/", "hv/svm/", "hv/host/")), \
                            f"PROHIBITED HV INTERNAL INCLUDE: {rel}:{i} -> {inc} ({resolved})"

base_mm = [
    cxx, "-std=c++20", "-ffreestanding", "-fno-exceptions", "-fno-rtti",
    f"-I{os.path.join(root, 'include')}",
    f"-I{os.path.join(root, 'hv')}",
    f"-I{hvpp}",
    "-MM",
]

for rel, full in hv_cpps:
    res = subprocess.run(base_mm + [full], capture_output=True, text=True)
    assert res.returncode == 0, f"-MM failed for {rel}: {res.stderr}"
    for tok in res.stdout.replace("\\\n", " ").split()[1:]:
        dep = os.path.relpath(os.path.normpath(tok), hvpp)
        assert not dep.startswith(("vm/", "mach/", "vmm/", "vmm.")), \
            f"TRANSITIVE REVERSE DEP (HV->UPPER): {rel} -> {dep}"

for rel, full in vm_cpps:
    for extra in (["-DSYLE_UEFI_BSP_PROVIDER"], ["-DSYLE_UEFI_BSP_PROVIDER", "-DSYLE_HOST_PARALLEL"]):
        res = subprocess.run(base_mm + extra + [full], capture_output=True, text=True)
        assert res.returncode == 0, f"-MM failed for {rel} {extra}: {res.stderr}"
        for tok in res.stdout.replace("\\\n", " ").split()[1:]:
            dep = os.path.relpath(os.path.normpath(tok), hvpp)
            assert not dep.startswith(("mach/", "vmm/", "vmm.")), \
                f"TRANSITIVE REVERSE DEP (VM->UPPER): {rel} {extra} -> {dep}"
            assert not dep.startswith("hv/host/") and "firmware_host_pool.h" not in dep, \
                f"TRANSITIVE HV HOST/POOL LEAK IN VM: {rel} {extra} -> {dep}"
            if rel.startswith("vm/vmem/"):
                assert dep != "hv/hv.hpp", \
                    f"TRANSITIVE HV ROOT LEAK IN VMEM: {rel} {extra} -> {dep}"

for rel, full in vmm_cpps:
    for extra in ([], ["-DSYLE_HOST_PARALLEL"]):
        res = subprocess.run(base_mm + extra + [full], capture_output=True, text=True)
        assert res.returncode == 0, f"-MM failed for {rel} {extra}: {res.stderr}"
        for tok in res.stdout.replace("\\\n", " ").split()[1:]:
            dep = os.path.relpath(os.path.normpath(tok), hvpp)
            assert not dep.startswith("mach/"), \
                f"TRANSITIVE REVERSE DEP (VMM->MACH): {rel} {extra} -> {dep}"
            assert not dep.startswith("hv/host/") and "firmware_host_pool.h" not in dep, \
                f"TRANSITIVE HV HOST/POOL LEAK IN VMM: {rel} {extra} -> {dep}"

for rel, full in mach_cpps:
    for extra in (["-DSYLE_UEFI_BSP_PROVIDER"], ["-DSYLE_UEFI_BSP_PROVIDER", "-DSYLE_HOST_PARALLEL"]):
        res = subprocess.run(base_mm + extra + [full], capture_output=True, text=True)
        assert res.returncode == 0, f"-MM failed for {rel} {extra}: {res.stderr}"
        for tok in res.stdout.replace("\\\n", " ").split()[1:]:
            dep = os.path.relpath(os.path.normpath(tok), hvpp)
            assert "firmware_host_pool.h" not in dep, \
                f"TRANSITIVE HOST_POOL LEAK IN MACH: {rel} {extra} -> {dep}"

# Phase C3: Ensure hv/hv.hpp and hv/abi/cpu_abi.h stay free of hv/host/* and firmware_host_pool.h
for hdr_rel in ("hv/hv.hpp", "hv/abi/cpu_abi.h"):
    hdr_full = os.path.join(hvpp, hdr_rel)
    for extra in (
        ["-x", "c++-header"],
        ["-x", "c++-header", "-DSYLE_NESTED_VMX"],
        ["-x", "c++-header", "-DSYLE_HOST_PARALLEL"],
        ["-x", "c++-header", "-DSYLE_HOST_PARALLEL", "-DSYLE_NESTED_VMX"],
    ):
        res = subprocess.run(base_mm + extra + [hdr_full], capture_output=True, text=True)
        assert res.returncode == 0, f"-MM failed for {hdr_rel} {extra}: {res.stderr}"
        for tok in res.stdout.replace("\\\n", " ").split()[1:]:
            dep = os.path.relpath(os.path.normpath(tok), hvpp)
            assert not dep.startswith("hv/host/") and "firmware_host_pool.h" not in dep, \
                f"TRANSITIVE HV HOST/POOL LEAK IN {hdr_rel} {extra}: {dep}"

# Phase C1/C2 anti-resurrection gate for retired HV compatibility APIs
retired_hv_syms = (
    r"\bbind_backend\b",
    r"\bbind_lanes\b",
    r"\bbind_lane_access\b",
    r"\breset_lanes\b",
    r"\bbind_nested\b",
    r"\bmake_ept_mmu\b",
    r"\bsyle_hvcpu_run_list\b",
    r"\bsyle_msr_list_run_cpu\b",
    r"\bphysical_backing_ops\b",
    r"\bmemory_consumers\b",
    r"\bmemory_phase\b",
    r"\bmemory_status\b",
    r"\bbind_provider\b",
)
for core_rel in ("hv/hv.hpp", "hv/hv.cpp", "hv/hvcpu.hpp", "hv/hvcpu.cpp",
                 "hv/hvmem.hpp", "hv/hvmem.cpp", "hv/abi/cpu_abi.h"):
    with open(os.path.join(hvpp, core_rel), encoding="utf-8") as fh:
        for i, line in enumerate(fh, 1):
            for pat in retired_hv_syms:
                assert not re.search(pat, line), \
                    f"RETIRED HV COMPAT API RESURRECTED: {core_rel}:{i} matches {pat}"

# Phase D2 anti-resurrection gate for retired hvcpu legacy C-bank APIs
retired_hvcpu_syms = (
    r"\battach_legacy_bank\b",
    r"\blegacy_bank\b",
    r"\bbind_native\b",
    r"\bbind_architecture\b",
    r"\bstate_identity\b",
    r"\bread_register\b",
    r"\bwrite_register\b",
    r"\bwrite_controls\b",
    r"\binvalidate_exit\b",
    r"\bread_exit\b",
    r"\bread_extended\b",
    r"\bwrite_extended\b",
    r"\bbackend_read_register\b",
    r"\bbackend_write_register\b",
    r"\bbackend_read_extended\b",
    r"\bbackend_write_extended\b",
    r"\brestore_host\b",
    r"\bsyle_hvcpu_init\b",
    r"\bsyle_hvcpu_restore_host\b",
    r"\bsyle_hvcpu_run_raw\b",
    r"\bcpu_control_commit\b",
)
for cpu_rel in ("hv/hvcpu.hpp", "hv/hvcpu.cpp", "hv/detail/hv_backend.hpp"):
    with open(os.path.join(hvpp, cpu_rel), encoding="utf-8") as fh:
        for i, line in enumerate(fh, 1):
            for pat in retired_hvcpu_syms:
                assert not re.search(pat, line), \
                    f"RETIRED HVCPU C-BANK API RESURRECTED: {cpu_rel}:{i} matches {pat}"
# Ensure zero .h/.hpp dual-header stems remain in production hvpp/
stems = {}
for dp, _, fns in os.walk(hvpp):
    for fn in fns:
        full = os.path.join(dp, fn)
        rel = os.path.relpath(full, hvpp)
        if rel.startswith(("tests/", "docs/")):
            continue
        base, ext = os.path.splitext(rel)
        if ext in (".h", ".hpp"):
            stems.setdefault(base, set()).add(ext)
for base, exts in sorted(stems.items()):
    assert not ({".h", ".hpp"} <= exts), f"DUAL HEADER (.h + .hpp): hvpp/{base}"

# Ensure hvpp/hv/ top-level contains only core HV domain primitives (host/* and abi/* live in subdirs)
hv_top_allowed = {
    "hv.cpp", "hv.hpp", "hv_types.hpp", "hvcpu.cpp", "hvcpu.hpp",
    "hvdev.cpp", "hvdev.hpp", "hvmem.cpp", "hvmem.hpp",
}
hv_top_actual = {
    fn for fn in os.listdir(os.path.join(hvpp, "hv"))
    if os.path.isfile(os.path.join(hvpp, "hv", fn))
}
extra_top = sorted(hv_top_actual - hv_top_allowed)
assert not extra_top, f"UNEXPECTED TOP-LEVEL hvpp/hv/ FILES (place in hv/host/ or hv/abi/): {extra_top}"
EOF

# 2. Freestanding C++20 header closure, bare-metal link (-O1/-O2), and M6 TU audit.
cat > "$tmp/closure.cpp" << EOF
#include "$root/hvpp/hv/abi/mmu.hpp"
#include "$root/hvpp/vm/irq/virq.hpp"
#include "$root/hvpp/vm/vcpu/cpu_model.hpp"
#include "$root/hvpp/vm/vcpu/exc_unit.hpp"
#include "$root/hvpp/vm/vcpu/idle_pol.hpp"
#include "$root/hvpp/vm/devices/dev_ops.hpp"
#include "$root/hvpp/vm/devices/fw_devs.hpp"
#include "$root/hvpp/vm/bus.hpp"
#include "$root/hvpp/vmm/memmgr.hpp"
#include "$root/hvpp/vmm/devmgr.hpp"
#include "$root/hvpp/mach/mach.hpp"
#include "$root/hvpp/mach/firmware_mem_binding.hpp"
#include "$root/hvpp/vmm.hpp"

constinit syle::bus g_closure_bus{};
constinit syle::memmgr g_closure_memmgr{};
constinit syle::devmgr g_closure_devmgr{};
constinit syle::machine g_closure_machine{};

extern "C" int closure_probe(void) {
    return (sizeof(g_closure_bus) > 0 &&
            g_closure_memmgr.active_count(0) == 0 &&
            g_closure_devmgr.assigned_count(0) == 0 &&
            !g_closure_machine.built() && !g_closure_machine.failed()) ? 0 : 1;
}

extern "C" void _start(void) {
    volatile int rc = closure_probe();
    (void)rc;
    for (;;) {}
}
EOF

FLAGS="-std=c++20 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only -fno-pic -fno-pie -Wall -Wextra -Werror"

for opt in -O1 -O2; do
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" \
        -c "$tmp/closure.cpp" -o "$tmp/closure_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" \
        -c "$root/hvpp/vmm/memmgr.cpp" -o "$tmp/memmgr_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" \
        -c "$root/hvpp/vmm/devmgr.cpp" -o "$tmp/devmgr_${opt#-}.o"
    ld -nostdlib -static -e _start \
        "$tmp/closure_${opt#-}.o" "$tmp/memmgr_${opt#-}.o" "$tmp/devmgr_${opt#-}.o" \
        -o "$tmp/closure_${opt#-}.elf"

    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" \
        -c "$root/hvpp/mach/firmware_mem_binding.cpp" -o "$tmp/fmb_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" \
        -c "$root/hvpp/vmm_memory.cpp" -o "$tmp/vmm_mem_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -DSYLE_UEFI_BSP_PROVIDER -I"$root/include" -I"$root/hv" -I"$root/hvpp" \
        -c "$root/hvpp/vm/firmware_dispatch.cpp" -o "$tmp/fd_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -DSYLE_UEFI_BSP_PROVIDER -I"$root/include" -I"$root/hv" -I"$root/hvpp" \
        -c "$root/hvpp/mach/firmware_dispatch_bind.cpp" -o "$tmp/fdb_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" \
        -c "$root/hvpp/vm/devices/virtio_blk/ram_adapter.cpp" -o "$tmp/ra_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" \
        -c "$root/hvpp/vm/vmem/firmware_ram_access.cpp" -o "$tmp/fra_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" \
        -c "$root/hvpp/vm/vmem/vmem_ad.cpp" -o "$tmp/vad_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" \
        -c "$root/hvpp/vm/vcpu/firmware_vcpu_exits.cpp" -o "$tmp/fve_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" \
        -c "$root/hvpp/vm/irq/apic_ad.cpp" -o "$tmp/aad_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" \
        -c "$root/hvpp/vm/devices/platform_chipset.cpp" -o "$tmp/pc_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" \
        -c "$root/hvpp/mach/pci_passthrough.cpp" -o "$tmp/pci_pt_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" \
        -c "$root/hvpp/hv/hvdev.cpp" -o "$tmp/hvdev_${opt#-}.o"
    ${CXX:-g++} $FLAGS $opt -I"$root/include" -I"$root/hv" -I"$root/hvpp" \
        -c "$root/hvpp/hv/vmx/vmx_backend.cpp" -o "$tmp/vmx_be_${opt#-}.o"

    for obj in "$tmp/closure_${opt#-}.o" "$tmp/memmgr_${opt#-}.o" "$tmp/devmgr_${opt#-}.o" \
               "$tmp/fmb_${opt#-}.o" "$tmp/vmm_mem_${opt#-}.o" "$tmp/fd_${opt#-}.o" \
               "$tmp/fdb_${opt#-}.o" "$tmp/ra_${opt#-}.o" "$tmp/fra_${opt#-}.o" "$tmp/vad_${opt#-}.o" \
               "$tmp/fve_${opt#-}.o" "$tmp/aad_${opt#-}.o" "$tmp/pc_${opt#-}.o" \
               "$tmp/pci_pt_${opt#-}.o" "$tmp/hvdev_${opt#-}.o" "$tmp/vmx_be_${opt#-}.o"; do
        if readelf -S "$obj" | grep -qE '\.(init_array|fini_array|ctors|dtors)'; then
            echo "FAIL: $obj emitted static constructor/destructor section" >&2
            exit 1
        fi
        if nm -u "$obj" | grep -qE '__cxa|_Unwind|__gxx|_Znwm'; then
            echo "FAIL: $obj imported C++ runtime helper" >&2
            exit 1
        fi
    done
done

# 3. Full 4-layer production symbol-provider DAG audit (ALL HV, VM, Machine & VMM TUs).
python3 - "$root" "$tmp" "${CXX:-g++}" << 'EOF'
import os, subprocess, sys

root, tmp, cxx = sys.argv[1], sys.argv[2], sys.argv[3]
hvpp = os.path.join(root, "hvpp")

hv_srcs, vm_srcs, mach_srcs, vmm_srcs = [], [], [], []
for dp, _, fns in os.walk(hvpp):
    for fn in sorted(fns):
        if not fn.endswith(".cpp"):
            continue
        rel = os.path.relpath(os.path.join(dp, fn), hvpp)
        if rel.startswith(("tests/", "docs/")) or rel == "hv/host/cache_kvm_native.cpp":
            continue
        if rel.startswith("hv/"):
            hv_srcs.append(rel)
        elif rel.startswith("vm/"):
            vm_srcs.append(rel)
        elif rel.startswith("mach/"):
            mach_srcs.append(rel)
        elif rel.startswith("vmm/") or rel.startswith("vmm"):
            vmm_srcs.append(rel)

assert len(hv_srcs) >= 35 and len(vm_srcs) >= 100 and len(mach_srcs) >= 10 and len(vmm_srcs) >= 5, (
    f"Unexpected TU counts: HV={len(hv_srcs)} VM={len(vm_srcs)} Mach={len(mach_srcs)} VMM={len(vmm_srcs)}"
)

base_flags = [
    cxx, "-std=c++20", "-ffreestanding", "-fno-exceptions", "-fno-rtti",
    "-fno-threadsafe-statics", "-fno-use-cxa-atexit", "-mno-red-zone", "-mgeneral-regs-only",
    "-fno-pic", "-fno-pie", "-O2",
    f"-I{os.path.join(root, 'include')}",
    f"-I{os.path.join(root, 'hv')}",
    f"-I{hvpp}",
    "-c",
]
extra_flags = {
    "hv/host/host_mp.cpp": ["-DSYLE_HOST_PARALLEL", "-DSYLE_NESTED_VMX"],
    "hv/host/host_pool.cpp": ["-DSYLE_HOST_PARALLEL", "-DSYLE_NESTED_VMX"],
    "hv/host/host_parallel.cpp": ["-DSYLE_HOST_PARALLEL"],
    "hv/vmx/vmx_native.cpp": ["-DSYLE_NESTED_VMX"],
    "hv/vmx/cpu_native.cpp": ["-DSYLE_NESTED_VMX"],
    "vm/firmware_dispatch.cpp": ["-DSYLE_UEFI_BSP_PROVIDER"],
    "mach/firmware_dispatch_bind.cpp": ["-DSYLE_UEFI_BSP_PROVIDER"],
    "vm/bsp_exits.cpp": ["-DSYLE_UEFI_BSP_PROVIDER"],
    "vm/bsp_runtime.cpp": ["-DSYLE_UEFI_BSP_PROVIDER"],
    "vm/runtime_parallel.cpp": ["-DSYLE_HOST_PARALLEL"],
}

def compile_nm(rel):
    obj = os.path.join(tmp, "sym_" + rel.replace("/", "_") + ".o")
    extra = list(extra_flags.get(rel, []))
    if rel.startswith("hv/vmx/nested/") or rel.startswith("hv/svm/"):
        extra.append("-DSYLE_NESTED_VMX")
    res = subprocess.run(base_flags + extra + [os.path.join(hvpp, rel), "-o", obj], capture_output=True, text=True)
    assert res.returncode == 0, f"Compile failed for hvpp/{rel}:\n{res.stderr}"
    defs = {
        l.split()[-1]
        for l in subprocess.check_output(["nm", "--defined-only", "-g", obj], text=True).splitlines()
        if l.strip()
    }
    undefs = {
        l.split()[-1]
        for l in subprocess.check_output(["nm", "-u", obj], text=True).splitlines()
        if l.strip()
    }
    return defs, undefs

upper_defs = {}
for rel in mach_srcs + vmm_srcs:
    defs, _ = compile_nm(rel)
    for sym in defs:
        upper_defs[sym] = rel

vm_defs = {}
for rel in vm_srcs:
    defs, undefs = compile_nm(rel)
    for sym in defs:
        vm_defs[sym] = rel
    bad = sorted((sym, upper_defs[sym]) for sym in undefs if sym in upper_defs)
    assert not bad, f"VM->UPPER SYMBOL DEP in hvpp/{rel}: {bad}"

hv_upper_defs = dict(vm_defs)
hv_upper_defs.update(upper_defs)
for rel in hv_srcs:
    _, undefs = compile_nm(rel)
    bad = sorted((sym, hv_upper_defs[sym]) for sym in undefs if sym in hv_upper_defs)
    assert not bad, f"HV->UPPER SYMBOL DEP in hvpp/{rel}: {bad}"
EOF

# 4. Standalone C11 freestanding compile gate for all hvpp/hv/abi/*.h headers.
for h in "$root"/hvpp/hv/abi/*.h; do
    for defs in "" "-DSYLE_NESTED_VMX" "-DSYLE_HOST_PARALLEL" "-DSYLE_NESTED_VMX -DSYLE_HOST_PARALLEL"; do
        printf '#include "%s"\nint syle_c11_abi_gate(void) { return 0; }\n' "$h" > "$tmp/abi_c11.c"
        ${CC:-gcc} -std=c11 -ffreestanding -Wall -Wextra -Werror $defs -c "$tmp/abi_c11.c" -o "$tmp/abi_c11.o"
    done
done

echo "arch_closure: 4-layer transitive -MM DAG, full HV/VM-vs-upper symbol-provider DAG, zero Guest OS macros, freestanding -O1/-O2 bare link, C11 ABI & TU audit PASS"
