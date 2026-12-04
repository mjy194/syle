#!/bin/sh
# Host-only contracts. No VM, guest, QEMU or firmware execution.
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
CC=python3 "$syle_test_root/tools/host_cc.py"
export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0}
run() {
 name=$1; shift
 python3 "$syle_test_root/tools/host_cc.py" -std=c11 -Ikrnl -Ihv -Wall -Wextra -Werror -fsanitize=address,undefined -g "$@" -o "$tmp/$name"
 "$tmp/$name"
}
for n in linux_boot linux_boot_reservations linux_boot_tss linux_guest_memory linux_vcpu_host linux_vcpu_host_alias linux_vcpu_prepare; do sh "krnl/tests/$n.sh"; done
sh hv/tests/active_vmcs.sh
sh hv/tests/vmx_headers.sh
sh hv/tests/host_debug.sh
sh hv/tests/host_block_headers.sh
sh krnl/tests/host_block.sh
sh krnl/tests/host_pointer.sh
sh krnl/tests/host_i8042.sh
sh krnl/tests/host_dma.sh
sh krnl/tests/host_dma_lifecycle.sh
sh krnl/tests/pci_discovery.sh
sh krnl/tests/pci_pt.sh
sh krnl/tests/xhci_failure_log.sh
sh krnl/tests/xhci_buffers.sh
sh hv/tests/instance.sh
sh hv/tests/backend_capture.sh
sh hv/tests/backend_read.sh
sh hv/tests/diagnostic_vmcs.sh
sh hv/tests/cpu_session.sh
sh hv/tests/cpu_close.sh
sh hv/tests/management_enable.sh
sh hv/tests/firmware_resources.sh
sh krnl/tests/firmware_vcpu_host.sh
sh hv/tests/firmware_control.sh
sh hv/tests/firmware_install.sh
sh hv/tests/hpet.sh
sh hv/tests/ioapic_context.sh
sh hv/tests/tpr_shadow.sh
sh hv/tests/paging_controls.sh
sh krnl/tests/firmware_debug_read.sh
sh krnl/tests/firmware_boot_debug.sh
for n in firmware_vars_rom firmware_code_rom firmware_vars_dirty_transaction; do sh "krnl/tests/$n.sh"; done
sh krnl/tests/firmware_apic_accessed.sh
sh krnl/tests/firmware_apic_svr_dirty.sh
sh krnl/tests/firmware_tpm_transaction.sh
sh krnl/tests/firmware_wbinvd.sh
sh hv/tests/cache_retire.sh
sh hv/tests/vmx_retirement_capture.sh
sh hv/tests/hpet_delivery.sh
sh hv/tests/hpet_commit.sh
sh hv/tests/hpet_owner.sh
sh hv/tests/legacy_owner.sh
sh hv/tests/legacy_dispatch_owner.sh
sh hv/tests/legacy_isa_access.sh
sh hv/tests/clock_owner.sh
sh hv/tests/clock_init_owner.sh
sh hv/tests/reference_clock_owner.sh
sh hv/tests/pit2_owner.sh
sh hv/tests/platform_control_owner.sh
sh hv/tests/platform_control.sh
sh hv/tests/block_work_owner.sh
sh hv/tests/disk_irq_owner.sh
sh hv/tests/block_binding_owner.sh
sh hv/tests/disk_io_owner.sh
sh hv/tests/retiring_io_dispatch.sh
sh hv/tests/gp_admission.sh
sh hv/tests/exception_owner.sh
sh hv/tests/debug_pf_completion.sh
sh hv/tests/debug_pf_inject.sh
sh hv/tests/debug_pf_control.sh
sh hv/tests/ap_gp_event.sh
sh hv/tests/event_ownership.sh
sh hv/tests/pic_event_owner.sh
sh hv/tests/pic_route_owner.sh
sh hv/tests/pic_adapter_owner.sh
sh hv/tests/pic_capabilities.sh
sh hv/tests/uart_outs_owner.sh
sh hv/tests/instruction_fetch_owner.sh
sh hv/tests/device_mov.sh
# Firmware memory ownership, explicit paging and instruction retirement.
sh hv/tests/hvmem.sh
sh hv/tests/memory_lifecycle.sh
SYLE_MEMORY_TEST_PROFILE=windows sh hv/tests/memory_lifecycle.sh
sh hv/tests/firmware_memory_owner.sh
for n in firmware_memory firmware_mmio_memory firmware_pause firmware_tsc_read firmware_disk virtio_rw; do sh "krnl/tests/$n.sh"; done
for n in linux_high_pf_data linux_high_pf linux_efer_commit linux_pt_diag; do run "$n" "krnl/tests/$n.c" "hv/$n.c"; done
run uart krnl/tests/linux_uart_io.c hv/linux_uart_io.c hv/guest_uart.c
run cpu krnl/tests/linux_cpu_commit.c hv/linux_cpu_commit.c hv/linux_vcpu_policy.c
run gs krnl/tests/linux_gs_commit.c hvpp/vm/vcpu/msr.cpp hvpp/vm/vcpu/state.cpp hvpp/hv/hvcpu.cpp
for n in linux_pf_guard linux_pf_guard_v5; do run "$n" "krnl/tests/$n.c" "hv/$n.c" hv/linux_vcpu_event.c; done
run permissions krnl/tests/linux_pt_permissions.c hv/linux_pt_permissions.c hv/linux_pt_diag.c
for n in linux_vcpu_policy linux_vcpu_event; do run "$n" "host-tests/$n.c" "hv/$n.c"; done
run linux_vcpu_msr host-tests/linux_vcpu_msr.c hvpp/vm/vcpu/msr.cpp hvpp/vm/vcpu/state.cpp hvpp/hv/hvcpu.cpp
run cr host-tests/linux_vcpu_cr.c hv/linux_vcpu_cr.c hv/linux_vcpu_policy.c
run state krnl/host-tests/linux_vcpu_state.c hvpp/vm/vcpu/state.cpp hvpp/hv/hvcpu.cpp
run backend -DLVB_HOST_TEST krnl/host-tests/linux_vcpu_backend.c hvpp/hv/vmx_native.cpp
run msr-bank krnl/host-tests/linux_msr_bank.c hvpp/vm/vcpu/msr.cpp hvpp/vm/vcpu/state.cpp hvpp/hv/hvcpu.cpp
run uart-model krnl/tests/linux_uart.c hvpp/vm/devices/uart/model.c
run uart-model-io krnl/tests/linux_uart_model_io.c hvpp/vm/devices/pio_adapters.cpp hvpp/vm/devices/uart/model.c hvpp/vm/devices/legacy_isa.c hvpp/vm/devices/pit/channel2.c hvpp/vm/devices/pit/channel0.c hvpp/vm/devices/pic/master.c hvpp/vm/devices/pic/masked.c hvpp/vm/devices/uart/runtime.c
run uart-runtime krnl/tests/linux_uart_runtime.c hvpp/vm/devices/uart/runtime.c hvpp/vm/devices/pio_adapters.cpp  hvpp/vm/devices/uart/model.c hvpp/vm/devices/legacy_isa.c hvpp/vm/devices/pit/channel2.c hvpp/vm/devices/pit/channel0.c hvpp/vm/devices/pic/master.c hvpp/vm/devices/pic/masked.c
run external-irq krnl/tests/linux_external_irq.c hv/linux_external_irq.c
run irq-adapter krnl/tests/linux_irq_adapter.c hv/linux_irq_adapter.c hv/lapic.c hvpp/vm/devices/ioapic.c hv/linux_external_irq.c
run acpi-topology krnl/tests/linux_acpi_topology.c hv/linux_acpi_topology.c
run acpi-install krnl/tests/linux_acpi_install.c hv/linux_acpi_install.c hv/linux_acpi_topology.c
sh krnl/tests/guest_apic.sh
sh hv/tests/runtime_priority.sh
sh hv/tests/lapic_handoff.sh
sh hv/tests/event_commit.sh
sh hv/tests/nested_lapic_transfer.sh
sh hv/tests/nested_cache_intercept.sh
sh hv/tests/nested_cache_commit.sh
sh krnl/tests/linux_apic_msr.sh
run guest-irq-adapter krnl/tests/linux_guest_irq_adapter.c hv/linux_guest_irq_adapter.c hvpp/vm/vcpu/guest_apic.c hv/lapic.c hv/lapic_timer.c hvpp/vm/devices/ioapic.c
sh krnl/tests/guest_mmio_mov.sh
sh krnl/tests/linux_mmio_memory.sh
SOURCE="$root" APIC_DEPS="$root/hv" IOAPIC_DEPS="$root/hv" OUTPUT="$tmp/apic-irq-combo" sh krnl/tests/run_linux_apic_irq_combo.sh
sh krnl/tests/linux_apic_mmio.sh
sh krnl/tests/linux_apic_dispatch.sh
sh krnl/tests/linux_guest_irq_glue.sh
sh krnl/tests/linux_cpu_profile.sh
run acpi-reduced krnl/tests/linux_acpi_reduced.c hv/linux_acpi_reduced.c hv/linux_acpi_topology.c
run acpi-reduced-install krnl/tests/linux_acpi_reduced_install.c hv/linux_acpi_reduced_install.c hv/linux_acpi_reduced.c hv/linux_acpi_topology.c
sh krnl/tests/linux_profile_gate.sh
sh krnl/tests/linux_profile_activation.sh
sh krnl/tests/linux_profile_prepare.sh
sh krnl/tests/linux_profile_service.sh
sh krnl/tests/linux_pf_diagnostic.sh
sh krnl/tests/managed_host_context.sh
sh krnl/tests/host_smp_boot.sh
sh krnl/tests/host_smp_topology.sh
sh krnl/tests/host_smp_start.sh
sh krnl/tests/host_ap.sh
sh krnl/tests/linux_profile_lifecycle.sh
sh krnl/tests/linux_nonpresent_pf.sh
sh krnl/tests/linux_nonpresent_dispatch.sh
sh krnl/tests/linux_pit2.sh
sh krnl/tests/pit0.sh
sh krnl/tests/pic0.sh
sh krnl/tests/pic0_glue.sh
sh krnl/tests/guest_wait.sh
sh krnl/tests/linux_clock_dispatch.sh
sh krnl/tests/linux_disabled_apic.sh
sh krnl/tests/linux_disabled_apic_dispatch.sh
sh krnl/tests/linux_invlpg_dispatch.sh
sh krnl/tests/linux_sysenter_dispatch.sh
sh krnl/tests/linux_debug_disabled_dispatch.sh
sh krnl/tests/linux_pic_mask_dispatch.sh
sh krnl/tests/linux_pic_init_dispatch.sh
sh krnl/tests/linux_pause_dispatch.sh
sh krnl/tests/linux_rtc_dispatch.sh
# Native harness uses CPL3 refusal/fixup and user FX state only. Do not apply
# sanitizer instrumentation across the intentional FX-state exchange.
python3 "$syle_test_root/tools/host_cc.py" -std=c11 -Ikrnl -Ihv -Wall -Wextra -Werror -mgeneral-regs-only -mno-red-zone -fno-pie -no-pie krnl/host-tests/linux_vcpu_native.c krnl/host-tests/linux_vcpu_native_fx.S hvpp/hv/cpu_native.cpp hvpp/hv/cpu_entry.S hvpp/vm/vcpu/state.cpp hvpp/hv/hvcpu.cpp -o "$tmp/native"
"$tmp/native"
python3 krnl/tests/linux_cpu_v8_budget.py
printf '%s\n' 'PASS host contracts only; Linux boot and VM execution not tested'

sh krnl/tests/pic0_ports.sh
sh krnl/tests/pit0_transaction.sh
sh krnl/tests/legacy_irq_runtime.sh
sh krnl/tests/linux_legacy_dispatch.sh

sh krnl/tests/linux_port80.sh
sh krnl/tests/linux_port80_dispatch.sh

sh krnl/tests/linux_feature_control_dispatch.sh

sh krnl/tests/linux_misc_features_dispatch.sh

sh krnl/tests/linux_msr_gp_dispatch.sh

sh krnl/tests/linux_int3_dispatch.sh

sh krnl/tests/linux_progress_diag.sh

sh krnl/tests/linux_idle_dispatch.sh

sh krnl/tests/linux_uart_lcr_semantics.sh
sh krnl/tests/linux_uart_lcr_audit.sh

sh krnl/tests/linux_i8042_dispatch.sh

sh krnl/tests/pic_master_04.sh

sh krnl/tests/pic_master_04_glue.sh

sh krnl/tests/linux_pic04_integration.sh

sh krnl/tests/linux_cpl3_pf_diagnostic.sh

sh krnl/tests/linux_user_pf.sh

# Runtime profile and deterministic shell-frontend contracts (host only).
sh krnl/tests/linux_native_pf.sh
sh krnl/tests/linux_native_pf_dispatch.sh
sh krnl/tests/linux_pic04_uart_clock.sh
sh user/mgmt/tests/guest_continuous.sh
sh user/mgmt/tests/guest_shell_probe.sh
sh krnl/tests/host_uart_input.sh
sh user/mgmt/tests/guest_terminal.sh

sh krnl/tests/host_console.sh

# New M2 regression fixtures remain separate from historical input hashes.
sh user/mgmt/tests/guest_resume_probe.sh
sh guest/linux-baseline/test.sh
PYTHONDONTWRITEBYTECODE=1 python3 tools/test_managed_run.py
sh krnl/tests/linux_guest_memory_walk.sh

sh hv/tests/vcpu_binding.sh
sh hv/tests/pio_retire.sh
sh hv/tests/cpu_state.sh

sh hv/tests/vmx_binding.sh

sh hv/tests/page_resources.sh

sh hv/tests/ept_regions.sh
sh hv/tests/ept_execution_sync.sh

sh hv/tests/vclock_vdev.sh

sh hv/tests/vm_step_scheduler.sh

sh hv/tests/exit_dispatch.sh
sh hv/tests/firmware_dispatch.sh
sh hv/tests/registered_exits.sh
sh hv/tests/cr_exit.sh
sh hv/tests/msr_exit.sh
sh hv/tests/instruction_exits.sh
sh hv/tests/async_exits.sh
sh hv/tests/peer_stage.sh
sh hv/tests/burst_adapters.sh
sh hv/tests/ap_continuation.sh
sh hv/tests/ap_exit_receipt.sh
sh hv/tests/ap_cpu_exits.sh
sh hv/tests/cpu_instructions.sh
sh hv/tests/ap_instruction_dispatch.sh
sh hv/tests/cpu_exit.sh
sh hv/tests/runtime_abi_bridge.sh

sh hv/tests/arch_forward_chain.sh
sh hv/tests/smp_concurrency.sh
