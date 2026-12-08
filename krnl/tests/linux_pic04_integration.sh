#!/bin/sh
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$(dirname "$0")/../.."
out=$(mktemp -d /tmp/syle-pic04-combination.XXXXXX)
trap 'rm -rf "$out"' EXIT HUP INT TERM
python3 "$syle_test_root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -Ikrnl -Ihv krnl/host-tests/linux_pic04_integration.c hv/linux_nonpresent_pf.c hv/linux_profile_activation.c hv/linux_profile_gate.c hv/linux_cpu_profile.c hv/linux_acpi_reduced_install.c hv/linux_acpi_reduced.c hv/linux_acpi_topology.c hv/linux_ioapic_mmio.c hv/linux_apic_dispatch.c hv/linux_apic_mmio.c hv/linux_apic_msr.c hv/linux_mmio_memory.c hv/linux_guest_irq_glue.c hv/linux_guest_irq_adapter.c hv/linux_irq_glue.c hvpp/vm/external_irq.cpp hv/linux_irq_adapter.c hvpp/vm/devices/pit/channel2.cpp hvpp/vm/devices/pio_adapters.cpp hv/linux_disabled_apic.c hv/linux_invlpg.c hvpp/vm/vcpu/msr.cpp hv/linux_debug_disabled.c hvpp/vm/devices/pic/masked.cpp  hv/linux_pause.c hvpp/vm/devices/rtc.cpp hvpp/vm/devices/pit/channel0.cpp hv/pic0.c hv/pic0_ports.c hv/pic0_glue.c hv/pit0_transaction.c hvpp/vm/guest_wait.cpp hv/legacy_irq_runtime.c hvpp/vm/devices/linux_port80.cpp hv/linux_feature_control.c hv/linux_misc_features.c hv/linux_msr_gp.c hv/linux_idle_pit.c hv/linux_i8042_absent.c hv/linux_int3.c hv/linux_guest_dispatch.c hv/linux_user_pf.c hv/linux_guest_snapshot.c hvpp/vm/vcpu/microcode_model.cpp hvpp/vm/vcpu/cpu_commit.cpp hvpp/vm/vcpu/policy.cpp hv/linux_vcpu_cr.c   hv/linux_efer_commit.c  hvpp/vm/vcpu/state.cpp hvpp/hv/hvcpu.cpp hv/linux_pf_guard_v5.c hv/linux_vcpu_event.c hv/linux_high_pf.c hv/linux_high_pf_data.c hv/linux_pt_diag.c hv/linux_pt_permissions.c hvpp/vm/devices/uart/runtime.cpp   hvpp/vm/devices/uart/model.cpp hvpp/vm/vmem/guest_mmio_mov.cpp hvpp/vm/vcpu/lapic.cpp hvpp/vm/devices/ioapic.cpp hvpp/vm/devices/pic/master.cpp hvpp/vm/devices/pic/pic_master_04_glue.cpp hvpp/vm/devices/legacy_isa.cpp  hvpp/vm/devices/pic/pic04_runtime.cpp hv/linux_pic04_idle.c hv/linux_progress_diag.c -o "$out/test"
ASAN_OPTIONS=detect_leaks=0 "$out/test"
for f in hvpp/vm/devices/legacy_isa.cpp hvpp/vm/devices/pio_adapters.cpp hvpp/vm/devices/pic/pic04_runtime.cpp hv/linux_pic04_idle.c hv/linux_guest_dispatch.c hv/linux_user_pf.c hv/linux_progress_diag.c; do
 case "$f" in
 *.cpp)
 ${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only -mno-red-zone -Ikrnl -Ihv -c "$f" -o "$out/$(basename "$f").o" ;;
 *)
 cc -std=c11 -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only -mno-red-zone -Ikrnl -Ihv -c "$f" -o "$out/$(basename "$f").o" ;;
 esac
done
# Native entry configuration with the actual EFI include path available here.
efi=${EFI_INC:-/usr/include/efi}
for defs in '' '-DMG_LEGACY_PIC' '-DMG_EXPERIMENTAL_APIC' '-DMG_LEGACY_PIC04' '-DMG_LEGACY_PIC04 -DMG_PROGRESS_DIAG'; do
 cc -std=c11 -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only -mno-red-zone -DMG_FIXED_INPUTS_VERIFIED $defs -I"$efi" -I"$efi/x86_64" -Ikrnl -Ihv -Iinclude -c hv/linux_guest_startup.c -o "$out/startup.o"
done
if cc -std=c11 -ffreestanding -DMG_FIXED_INPUTS_VERIFIED -DMG_LEGACY_PIC -DMG_LEGACY_PIC04 -Ikrnl -Ihv -Iinclude -c hv/linux_guest_startup.c -o "$out/conflict.o" 2>"$out/conflict.log"; then
 echo "conflicting profiles incorrectly compiled" >&2; exit 1
fi
grep -q 'Legacy PIC and experimental APIC profiles are mutually exclusive' "$out/conflict.log"
