#!/bin/sh
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d /tmp/syle-lgd-test.XXXXXX)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
api=${SESSION_API_DIR:-hv}
# SESSION_API_DIR points to krnl/ in the verified session API archive when the
# manager-owned headers are not yet integrated. Never substitute guessed types.
test -r "$api/linux_guest_session.h"
test -r "$api/linux_guest_manager.h"
devices=${DEVICE_API_DIR:-hv}
apic=${GUEST_APIC_API_DIR:-hv}
decoder=${MMIO_DECODER_DIR:-hv}
sources='hv/linux_nonpresent_pf.c hv/linux_profile_activation.c hv/linux_profile_gate.c hv/linux_cpu_profile.c hv/linux_acpi_reduced_install.c hv/linux_acpi_reduced.c hv/linux_acpi_topology.c hv/linux_ioapic_mmio.c hv/linux_apic_dispatch.c hv/linux_apic_mmio.c hv/linux_apic_msr.c hv/linux_mmio_memory.c hv/linux_guest_irq_glue.c hv/linux_guest_irq_adapter.c hv/linux_irq_glue.c hv/linux_external_irq.c hv/linux_irq_adapter.c hv/devices/pit/channel2.c hv/vcpu/pit2_io.c hv/linux_disabled_apic.c hv/linux_invlpg.c hvpp/vm/vcpu/sysenter_msr.cpp hv/linux_debug_disabled.c hv/devices/pic/masked.c hv/vcpu/pic_mask_io.c hv/linux_pause.c hv/linux_rtc.c hv/devices/pit/channel0.c hv/pic0.c hv/pic0_ports.c hv/pic0_glue.c hv/pit0_transaction.c hv/guest_wait.c hv/legacy_irq_runtime.c hv/linux_port80.c hv/linux_feature_control.c hv/linux_misc_features.c hv/linux_msr_gp.c hv/linux_idle_pit.c hv/linux_i8042_absent.c hv/devices/pic/master.c hv/pic_master_04_glue.c hv/platform/legacy_isa.c hv/vcpu/legacy_io.c hv/linux_pic04_runtime.c hv/linux_pic04_idle.c hv/linux_int3.c hv/linux_guest_dispatch.c hv/linux_user_pf.c hv/linux_guest_snapshot.c hv/linux_microcode_model.c hv/linux_cpu_commit.c hv/linux_vcpu_policy.c hv/linux_vcpu_cr.c hvpp/vm/vcpu/gs_msr.cpp hvpp/vm/vcpu/gs_msr_stage.cpp hv/linux_efer_commit.c hvpp/vm/vcpu/msr_bank.cpp hvpp/vm/vcpu/cpu_state.cpp hvpp/hv/hvcpu.cpp hv/linux_pf_guard_v5.c hv/linux_vcpu_event.c hv/linux_high_pf.c hv/linux_high_pf_data.c hv/linux_pt_diag.c hv/linux_pt_permissions.c hv/devices/uart/runtime.c hv/vcpu/uart_runtime_io.c hv/vcpu/uart_model_io.c hv/devices/uart/model.c'
python3 "$syle_test_root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g -I"$apic" -I"$decoder" -I"$devices" -Ikrnl -Ihv -I"$api" krnl/host-tests/linux_debug_disabled_dispatch.c $sources "$apic/guest_apic.c" "$apic/lapic.c" "$apic/lapic_timer.c" "$decoder/guest_mmio_mov.c" "$devices/ioapic.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
for src in hv/linux_debug_disabled.c hv/devices/pic/masked.c hv/vcpu/pic_mask_io.c hv/linux_pause.c hv/linux_rtc.c hvpp/vm/vcpu/sysenter_msr.cpp hv/linux_debug_disabled.c hv/devices/pic/masked.c hv/vcpu/pic_mask_io.c hv/linux_pause.c hv/linux_rtc.c hv/devices/pit/channel0.c hv/pic0.c hv/pic0_ports.c hv/pic0_glue.c hv/pit0_transaction.c hv/guest_wait.c hv/legacy_irq_runtime.c hv/linux_port80.c hv/linux_feature_control.c hv/linux_misc_features.c hv/linux_msr_gp.c hv/linux_idle_pit.c hv/linux_i8042_absent.c hv/devices/pic/master.c hv/pic_master_04_glue.c hv/platform/legacy_isa.c hv/vcpu/legacy_io.c hv/linux_pic04_runtime.c hv/linux_pic04_idle.c hv/linux_int3.c hv/linux_guest_dispatch.c hv/linux_user_pf.c hv/linux_guest_snapshot.c; do
 case "$src" in
 *.cpp)
 ${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only -mno-red-zone -I"$apic" -I"$decoder" -I"$devices" -Ikrnl -Ihv -I"$api" -c "$src" -o "$tmp/$(basename "$src").o" ;;
 *)
 ${CC:-cc} -std=c11 -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only -mno-red-zone -I"$apic" -I"$decoder" -I"$devices" -Ikrnl -Ihv -I"$api" -c "$src" -o "$tmp/$(basename "$src").o" ;;
 esac
done
