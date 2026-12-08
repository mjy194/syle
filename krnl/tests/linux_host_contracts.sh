#!/bin/sh
# Host-only contracts. No VM, guest, QEMU or firmware execution.
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0}
run() {
 name=$1; shift
 python3 "$syle_test_root/tools/host_cc.py" -std=c11 -Ikrnl -Ihv -Wall -Wextra -Werror -fsanitize=address,undefined -g "$@" -o "$tmp/$name"
 "$tmp/$name"
}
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
sh hv/tests/host_mp.sh
sh hv/tests/host_pool.sh
sh krnl/tests/firmware_vcpu_host.sh
sh hv/tests/firmware_control.sh
sh hv/tests/firmware_install.sh
sh hv/tests/uefi_round_driver.sh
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
sh hv/tests/firmware_managed_lifecycle.sh
sh hv/tests/machine_control.sh
sh hv/tests/hv_multi_vendor.sh
for n in firmware_memory firmware_mmio_memory firmware_pause firmware_tsc_read firmware_disk virtio_rw; do sh "krnl/tests/$n.sh"; done
run cpu krnl/tests/linux_cpu_commit.c hvpp/vm/vcpu/cpu_commit.cpp hvpp/vm/vcpu/policy.cpp
run gs krnl/tests/linux_gs_commit.c hvpp/vm/vcpu/msr.cpp hvpp/vm/vcpu/state.cpp hvpp/hv/hvcpu.cpp
run linux_vcpu_policy host-tests/linux_vcpu_policy.c hvpp/vm/vcpu/policy.cpp
run linux_vcpu_msr host-tests/linux_vcpu_msr.c hvpp/vm/vcpu/msr.cpp hvpp/vm/vcpu/state.cpp hvpp/hv/hvcpu.cpp
run state krnl/host-tests/linux_vcpu_state.c hvpp/vm/vcpu/state.cpp hvpp/hv/hvcpu.cpp
run backend -DLVB_HOST_TEST krnl/host-tests/linux_vcpu_backend.c hvpp/hv/vmx/vmx_native.cpp
run msr-bank krnl/host-tests/linux_msr_bank.c hvpp/vm/vcpu/msr.cpp hvpp/vm/vcpu/state.cpp hvpp/hv/hvcpu.cpp
run uart-model krnl/tests/linux_uart.c hvpp/vm/devices/uart/model.cpp
run uart-model-io krnl/tests/linux_uart_model_io.c hvpp/vm/devices/pio_adapters.cpp hvpp/vm/devices/uart/model.cpp hvpp/vm/devices/legacy_isa.cpp hvpp/vm/devices/pit/channel2.cpp hvpp/vm/devices/pit/channel0.cpp hvpp/vm/devices/pic/master.cpp hvpp/vm/devices/pic/masked.cpp hvpp/vm/devices/uart/runtime.cpp
run uart-runtime krnl/tests/linux_uart_runtime.c hvpp/vm/devices/uart/runtime.cpp hvpp/vm/devices/pio_adapters.cpp  hvpp/vm/devices/uart/model.cpp hvpp/vm/devices/legacy_isa.cpp hvpp/vm/devices/pit/channel2.cpp hvpp/vm/devices/pit/channel0.cpp hvpp/vm/devices/pic/master.cpp hvpp/vm/devices/pic/masked.cpp
run external-irq krnl/tests/linux_external_irq.c hvpp/vm/external_irq.cpp
sh krnl/tests/guest_apic.sh
sh hv/tests/runtime_priority.sh
sh hv/tests/lapic_handoff.sh
sh hv/tests/event_commit.sh
sh hv/tests/nested_lapic_transfer.sh
sh hv/tests/nested_cache_intercept.sh
sh hv/tests/nested_cache_commit.sh
sh hv/tests/nested_glue.sh
sh hv/tests/nested_orchestrator.sh
sh hv/tests/device_exit_context.sh
sh krnl/tests/guest_mmio_mov.sh
sh krnl/tests/managed_host_context.sh
sh krnl/tests/host_smp_boot.sh
sh krnl/tests/host_smp_topology.sh
sh krnl/tests/host_smp_start.sh
sh krnl/tests/host_ap.sh
sh krnl/tests/linux_pit2.sh
sh krnl/tests/pit0.sh
sh krnl/tests/pic0.sh
sh krnl/tests/pic0_glue.sh
sh krnl/tests/guest_wait.sh
# Native harness uses CPL3 refusal/fixup and user FX state only. Do not apply
# sanitizer instrumentation across the intentional FX-state exchange.
python3 "$syle_test_root/tools/host_cc.py" -std=c11 -Ikrnl -Ihv -Wall -Wextra -Werror -mgeneral-regs-only -mno-red-zone -fno-pie -no-pie krnl/host-tests/linux_vcpu_native.c krnl/host-tests/linux_vcpu_native_fx.S hvpp/hv/vmx/cpu_native.cpp hvpp/hv/vmx/cpu_entry.S hvpp/vm/vcpu/state.cpp hvpp/hv/hvcpu.cpp -o "$tmp/native"
"$tmp/native"
printf '%s\n' 'PASS host contracts only; Linux boot and VM execution not tested'

sh krnl/tests/pic0_ports.sh
sh krnl/tests/pit0_transaction.sh
sh krnl/tests/legacy_irq_runtime.sh

sh krnl/tests/linux_port80.sh







sh krnl/tests/linux_uart_lcr_semantics.sh


sh krnl/tests/pic_master_04.sh

sh krnl/tests/pic_master_04_glue.sh




# Runtime profile and deterministic shell-frontend contracts (host only).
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

sh hv/tests/vcpu_binding.sh
sh hv/tests/vcpu_interrupts.sh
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
sh hv/tests/uefi_exit_routes.sh
sh hv/tests/bus.sh
sh hv/tests/vm_cpu.sh
sh hv/tests/diag.sh
sh hv/tests/cr_exit.sh
sh hv/tests/msr_exit.sh
sh hv/tests/instruction_exits.sh
sh hv/tests/async_exits.sh
sh hv/tests/peer_stage.sh
sh hv/tests/burst_adapters.sh
sh hv/tests/ap_continuation.sh
sh hv/tests/ap_runtime_routing.sh
sh hv/tests/runtime_parallel.sh
sh hv/tests/bsp_runtime.sh
sh hv/tests/ap_layout.sh
sh hv/tests/machine_vm_layout.sh
sh hv/tests/ap_exit_receipt.sh
sh hv/tests/ap_cpu_exits.sh
sh hv/tests/cpu_instructions.sh
sh hv/tests/ap_instruction_dispatch.sh
sh hv/tests/cpu_exit.sh
sh hv/tests/runtime_abi_bridge.sh
sh hv/tests/firmware_runtime_bindings.sh
sh hv/tests/vmx_mtrr_probe.sh

sh hv/tests/arch_forward_chain.sh
sh hv/tests/smp_concurrency.sh
