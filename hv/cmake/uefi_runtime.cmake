# Virtualization source selection and source-local definitions for M2.
# M2 diagnostics retain eight frames; the base observer defaults to four.
target_compile_definitions(syle_hv PRIVATE FOS_MAX_FRAMES=8u)
target_sources(syle_hv PRIVATE
    ${hvpp}/hv/hvcpu.cpp
    ${hvpp}/vmm/memmgr.cpp
    ${hvpp}/vmm/devmgr.cpp
    ${hvpp}/mach/mach.cpp
    ${hvpp}/vmm_cpu.cpp
    ${hvpp}/hv/hvmem.cpp
    ${hvpp}/mach/mach_mem.cpp
    ${hvpp}/vm/vmem/firmware_ram_access.cpp
    ${hvpp}/vm/vmem/vmem.cpp
    ${hvpp}/vm/vmem/vmem_regions.cpp
    ${hvpp}/mach/firmware_mem_binding.cpp
    ${hvpp}/vmm_memory.cpp
    ${hvpp}/hv/host/reference_clock.cpp
    ${hvpp}/vm/bus.cpp
    ${hvpp}/vm/devices/ps2_runtime.cpp
    ${hvpp}/vm/devices/pci_pt_access.cpp
    # Frozen optional legacy storage fallback (pending default PCIe NVMe passthrough):
    ${hvpp}/vm/devices/virtio_blk/backend.cpp
    ${hvpp}/vm/devices/virtio_blk/transport.cpp
    ${hvpp}/vm/devices/virtio_blk/rw_backend.cpp
    ${hvpp}/vm/devices/virtio_blk/rw_transport.cpp
    ${hvpp}/vm/devices/virtio_blk/work.cpp
    ${hvpp}/vm/devices/virtio_blk/ram_adapter.cpp
    ${hvpp}/vm/guest_control.cpp
    ${hvpp}/vm/vmem/firmware_layout.cpp
    ${hvpp}/mach/firmware_memory.cpp
    ${hvpp}/hv/host/page_resources.cpp
    ${hvpp}/hv/host/host_pool.cpp
    ${hvpp}/hv/host/host_pool_resources.cpp
    ${hvpp}/hv/abi/msr_list.cpp
    ${hvpp}/vm/vcpu/firmware_vcpu_plan.cpp
    ${hvpp}/mach/firmware.cpp
    ${hvpp}/vm/exception_handler.cpp
    ${hvpp}/hv/host/host_reference_clock.cpp
    ${hvpp}/vm/hpet_runtime.cpp
    ${hvpp}/vm/firmware_observe.cpp
    ${hvpp}/vm/persistent_runtime.cpp
    ${hvpp}/vm/legacy_disk_runtime.cpp
    ${hvpp}/vm/ap_entry_adapter.cpp
    ${hvpp}/vm/ap_instruction_route.cpp
    ${hvpp}/vm/async_exits.cpp
    ${hvpp}/vm/cr_exit.cpp
    ${hvpp}/vm/msr_exit.cpp
    ${hvpp}/vm/block_job_adapter.cpp
    ${hvpp}/vm/firmware_burst.cpp
    ${hvpp}/vm/firmware_dispatch.cpp
    ${hvpp}/vm/devices/disk_exit_adapter.cpp
    ${hvpp}/mach/boot_storage.cpp
    ${hvpp}/mach/firmware_start.cpp
    ${hvpp}/mach/firmware_memory_owner.cpp
    ${hvpp}/mach/firmware_dispatch_bind.cpp
    ${hvpp}/vm/devices/retiring_io.cpp
    ${hvpp}/vm/l2_event_adapter.cpp
    ${hvpp}/vm/devices/legacy_pic_adapter.cpp
    ${hvpp}/vm/devices/uart_exit_adapter.cpp
    ${hvpp}/mach/umach.cpp
    ${hvpp}/vm/l1_latency_monitor.cpp
    ${hvpp}/vm/devices/platform_chipset.cpp
    ${hvpp}/vm/devices/acpi_tables.cpp
    ${hvpp}/vm/irq/vlapic.cpp
    ${hvpp}/vm/irq/vtimer.cpp
    ${hvpp}/vm/irq/virq.cpp
    ${hvpp}/vm/vcpu/cpu_model.cpp
    ${hvpp}/vm/vcpu/exc_unit.cpp
    ${hvpp}/vm/vcpu/idle_pol.cpp
    ${hvpp}/vm/devices/fw_devs.cpp
    ${hvpp}/vm/vcpu/irq_router.cpp
    ${hvpp}/hv/vmx/vmx_session.cpp
    ${hvpp}/hv/vmx/vmx_native.cpp
    ${hvpp}/vm/vcpu/state.cpp
    ${hvpp}/vm/vcpu/ext/pmu.cpp
    ${hvpp}/vm/vcpu/instructions.cpp
    ${hvpp}/hv/vmx/cpu_native.cpp
    ${hvpp}/hv/native/host_fault.S
    ${hvpp}/hv/vmx/cpu_entry.S
    ${hvpp}/vm/irq/firmware_lint0_quiet.cpp
    ${hvpp}/vm/devices/firmware_platform_id.cpp
    ${hvpp}/vm/devices/firmware_port92.cpp
    ${hvpp}/vm/devices/firmware_cpuhp_absent.cpp
    ${hvpp}/vm/devices/firmware_cmos_memory.cpp
    ${hvpp}/vm/devices/firmware_fwcfg_target.cpp
    ${hvpp}/vm/devices/firmware_fwcfg_transaction.cpp
    ${hvpp}/vm/irq/firmware_preemption_resume.cpp
    ${hvpp}/vm/devices/firmware_cmos.cpp
    ${hvpp}/vm/devices/rtc.cpp
    ${hvpp}/vm/vcpu/firmware_active_cpu.cpp
    ${hvpp}/vm/irq/firmware_apic_guard.cpp
    ${hvpp}/vm/irq/firmware_timer_100m.cpp
    ${hvpp}/vm/irq/firmware_timer_100m_mmio.cpp
    ${hvpp}/vm/vcpu/events.cpp
    ${hvpp}/vm/vcpu/firmware_cpu_profile.cpp
    ${hvpp}/vm/devices/pio_adapters.cpp
    ${hvpp}/hv/host/host_clock_hv.cpp
    ${hvpp}/hv/host/host_clock_native.cpp
    ${hvpp}/hv/host/clock_reference_native.cpp
    ${hv}/mach_profile_backing.c
    ${hvpp}/vm/bsp_runtime.cpp
    ${hv}/runtime/firmware_runtime.cpp
    ${hv}/mach_profile.c
    ${hvpp}/vm/devices/firmware_piix_pm.cpp
    ${hvpp}/vm/devices/firmware_pmtimer.cpp
    ${hvpp}/hv/host/cache_kvm_native.cpp
    ${hvpp}/vm/vcpu/ext/cache.cpp
    ${hvpp}/vm/devices/firmware_tpm_absent.cpp
    ${hvpp}/vm/devices/firmware_tpm_transaction.cpp
    ${hvpp}/vm/devices/firmware_vars_rom.cpp
    ${hvpp}/vm/vmem/firmware_dirty_transaction.cpp
    ${hvpp}/vm/vmem/firmware_dirty_cas.cpp
    ${hvpp}/vm/devices/firmware_vars_dirty.cpp
    ${hvpp}/vm/devices/firmware_vars_dirty_transaction.cpp
    ${hvpp}/vm/vmem/firmware_accessed_cas.cpp
    ${hvpp}/vm/irq/firmware_apic_accessed.cpp
    ${hvpp}/vm/irq/firmware_apic_accessed_transaction.cpp
    ${hvpp}/vm/irq/firmware_apic_svr_dirty.cpp
    ${hvpp}/vm/irq/firmware_apic_svr_dirty_transaction.cpp
    ${hvpp}/vm/irq/firmware_timer_div2to1.cpp
    ${hvpp}/vm/irq/firmware_clock_apic_transaction.cpp
    ${PROJECT_BINARY_DIR}/fo-rom.S
    ${hvpp}/vm/external_irq.cpp
    ${hvpp}/vm/irq/firmware_timer_irq_owner.cpp
    ${hvpp}/vm/irq/firmware_timer_irq_import.cpp
    ${hvpp}/vm/irq/firmware_timer_irq_route.cpp
    ${hvpp}/vm/irq/firmware_timer_irq_session.cpp
    ${hvpp}/vm/irq/firmware_timer_irq_session_import.cpp
    ${hvpp}/vm/irq/firmware_irq_receipt.cpp
    ${hvpp}/vm/irq/firmware_irq_native_evidence.cpp
    ${hvpp}/vm/irq/firmware_timer_irq_delivery.cpp
    ${hvpp}/vm/irq/firmware_irq_window.cpp
    ${hvpp}/vm/irq/firmware_irq_apic.cpp
    ${hvpp}/vm/irq/firmware_irq_cr8.cpp
    ${hvpp}/vm/irq/firmware_irq_cr8_write.cpp
    ${hvpp}/vm/vcpu/firmware_cpu_mode_de.cpp
    ${hvpp}/vm/vcpu/firmware_active_cpu_de.cpp
    ${hvpp}/vm/vcpu/firmware_debug_read.cpp
    ${hvpp}/vm/irq/firmware_irq_lvt.cpp
    ${hvpp}/vm/devices/firmware_cmos_access.cpp
    ${hvpp}/vm/devices/firmware_fwcfg.cpp
    ${hvpp}/vm/vcpu/firmware_tsc_read.cpp
    ${hvpp}/vm/devices/firmware_pci_probe.cpp
    ${hvpp}/vm/devices/pci_serial.cpp
    ${hvpp}/vm/vcpu/firmware_halt.cpp
    ${hvpp}/vm/vcpu/firmware_pause.cpp
    ${hvpp}/vm/devices/firmware_code_rom.cpp
    ${hvpp}/vm/vcpu/msr.cpp
    ${hvpp}/vm/vcpu/firmware_boot_cpu.cpp
    ${hvpp}/vm/vcpu/firmware_cpu_mode.cpp
    ${hvpp}/vm/vmem/firmware_mmio_memory.cpp
    ${hvpp}/vm/vmem/mmio_memory.cpp
    ${hvpp}/vm/vcpu/firmware_active_cpu_tsc.cpp
    ${hvpp}/vm/vcpu/microcode_model.cpp
    ${hvpp}/vm/vcpu/cpu_commit.cpp
    ${hvpp}/vm/vcpu/policy.cpp
    ${hvpp}/vm/vcpu/firmware_boot_invlpg.cpp
    ${hvpp}/vm/vcpu/ext/debug.cpp
    ${hvpp}/vm/devices/linux_port80.cpp
    ${hvpp}/vm/devices/pic/pic04_runtime.cpp
    ${hvpp}/vm/devices/pic/pic_master_04_glue.cpp
    ${hvpp}/vm/guest_wait.cpp
    ${hvpp}/vm/vcpu/firmware_gp_policy.cpp
    ${hvpp}/mach/pci_passthrough.cpp
    ${hvpp}/vm/devices/pci_pt_mapping.cpp
    ${hvpp}/pci_pt_policy.cpp
    ${hvpp}/hv/host/pci_pt_hw.cpp
    ${hvpp}/vm/devices/firmware_ramfb.cpp
    ${hvpp}/vm/devices/ramfb_config.cpp
    ${hvpp}/vm/devices/firmware_display.cpp
)

set_property(SOURCE
    ${hvpp}/hv/hvcpu.cpp
    ${hvpp}/vmm/memmgr.cpp
    ${hvpp}/vmm/devmgr.cpp
    ${hvpp}/mach/mach.cpp
    ${hvpp}/vmm_cpu.cpp
    ${hvpp}/hv/hvmem.cpp
    ${hvpp}/mach/mach_mem.cpp
    ${hvpp}/vm/vmem/firmware_ram_access.cpp
    ${hvpp}/vm/vmem/vmem.cpp
    ${hvpp}/vm/vmem/vmem_regions.cpp
    ${hvpp}/mach/firmware_mem_binding.cpp
    ${hvpp}/vmm_memory.cpp
    ${hvpp}/vm/vmem/firmware_layout.cpp
    ${hvpp}/mach/firmware_memory.cpp
    ${hvpp}/hv/host/page_resources.cpp
    ${hvpp}/hv/host/host_pool.cpp
    ${hvpp}/hv/host/host_pool_resources.cpp
    ${hvpp}/hv/abi/msr_list.cpp
    ${hvpp}/hv/vmx/ept.cpp
    ${hvpp}/vm/vcpu/firmware_vcpu_plan.cpp
    ${hvpp}/mach/firmware.cpp
    ${hvpp}/hv/vmx/vmx_session.cpp
    ${hvpp}/hv/vmx/vmx_native.cpp
    ${hvpp}/vm/vcpu/state.cpp
    ${hvpp}/vm/vcpu/ext/pmu.cpp
    ${hvpp}/vm/vcpu/instructions.cpp
    ${hvpp}/vm/bsp_exits.cpp
    ${hvpp}/hv/vmx/cpu_native.cpp
    APPEND PROPERTY COMPILE_DEFINITIONS
    SYLE_FIRMWARE_PROBE)

set_property(SOURCE
    ${hvpp}/hv/native/host_fault.S
    APPEND PROPERTY COMPILE_DEFINITIONS
    LINUX_GUEST_PROBE)

set_property(SOURCE
    ${hvpp}/vm/irq/firmware_lint0_quiet.cpp
    ${hvpp}/vm/devices/firmware_platform_id.cpp
    ${hvpp}/vm/devices/firmware_port92.cpp
    ${hvpp}/vm/devices/firmware_cpuhp_absent.cpp
    ${hvpp}/vm/devices/firmware_cmos_memory.cpp
    ${hvpp}/vm/devices/firmware_fwcfg_target.cpp
    ${hvpp}/vm/irq/firmware_preemption_resume.cpp
    ${hvpp}/vm/devices/firmware_cmos.cpp
    ${hvpp}/vm/devices/rtc.cpp
    ${hvpp}/vm/vcpu/firmware_active_cpu.cpp
    ${hvpp}/vm/irq/firmware_apic_guard.cpp
    ${hvpp}/vm/irq/firmware_timer_100m.cpp
    ${hvpp}/vm/irq/firmware_timer_100m_mmio.cpp
    ${hvpp}/vm/vmem/guest_mmio_mov.cpp
    ${hvpp}/vm/vcpu/events.cpp
    ${hvpp}/vm/vcpu/firmware_cpu_profile.cpp
    ${hvpp}/vm/devices/pic/masked.cpp
    ${hvpp}/vm/devices/pio_adapters.cpp
    ${hvpp}/hv/host/host_clock_hv.cpp
    ${hvpp}/hv/host/host_clock_native.cpp
    ${hvpp}/hv/host/clock_reference_native.cpp
    APPEND PROPERTY COMPILE_DEFINITIONS
    SYLE_FIRMWARE_PROBE
    LRTC_FIRMWARE_COLD_BOOT)

set_property(SOURCE
    ${hvpp}/vm/devices/firmware_fwcfg_transaction.cpp
    APPEND PROPERTY COMPILE_DEFINITIONS
    FFC_RAMFB
    SYLE_FIRMWARE_PROBE
    LRTC_FIRMWARE_COLD_BOOT)

set_property(SOURCE
    ${hv}/runtime/firmware_runtime.cpp
    APPEND PROPERTY COMPILE_DEFINITIONS
    SYLE_FIRMWARE_CODE_ROM
    SYLE_FIRMWARE_PAUSE
    SYLE_FIRMWARE_HALT
    SYLE_FIRMWARE_CONSOLE
    SYLE_FIRMWARE_DISK
    SYLE_FIRMWARE_PERSISTENT
    SYLE_FIRMWARE_MANAGED
    SYLE_FIRMWARE_GRAPHICS
    SYLE_FIRMWARE_PROBE
    LRTC_FIRMWARE_COLD_BOOT
    SYLE_CACHE_KVM_FIXTURE
    SYLE_FIRMWARE_IRQ_FIXTURE)

set_property(SOURCE
    ${hvpp}/hv/host/cache_kvm_native.cpp
    APPEND PROPERTY COMPILE_DEFINITIONS
    SYLE_CACHE_KVM_FIXTURE)

set_property(SOURCE
    ${hvpp}/vm/irq/firmware_clock_apic_transaction.cpp
    APPEND PROPERTY COMPILE_DEFINITIONS
    SYLE_EXPERIMENTAL_DIV2_TO_1)

set_property(SOURCE
    ${hvpp}/vm/devices/firmware_fwcfg.cpp
    APPEND PROPERTY COMPILE_DEFINITIONS
    FFC_RAMFB
    FFC_NO_KERNEL_BLOBS
    FFC_BOOT_MENU_DEFAULT)

set_property(SOURCE
    ${hvpp}/vm/devices/firmware_pci_probe.cpp
    APPEND PROPERTY COMPILE_DEFINITIONS
    FPI_HOSTBRIDGE_READONLY_CONFIG
    FPI_HOSTBRIDGE_ENUM_NO_RESOURCES)

set_property(SOURCE
    ${hv}/mach_profile.c
    APPEND PROPERTY COMPILE_DEFINITIONS
    SYLE_FIRMWARE_BOOT_LINUX)


target_include_directories(syle_hv PRIVATE "${kernel}")
set(observer "${hv}/runtime/firmware_runtime.cpp")
# Both language views must select the same physical-pool layout. Runtime SMP
# is already target-wide; project the guest/profile decision here, not in HV.
set(host_pool_users ${observer} ${hvpp}/hv/host/host_pool.cpp ${hvpp}/hv/host/host_mp.cpp)
if(WINDOWS OR RUNTIME_VCPUS OR NESTED_VMX_TIMER)
    set_property(SOURCE ${host_pool_users} APPEND PROPERTY COMPILE_DEFINITIONS SYLE_FAST_REFERENCE)
endif()
# This C++ translation unit reads the firmware-owned nested_l1_context.
# Use the same source-local layout switches as the observer.
set(nested_context_users ${observer} ${hvpp}/hv/vmx/nested/vmx_nested_vmcs_state.cpp
    ${hvpp}/hv/vmx/nested/vmx_nested_glue.cpp ${hvpp}/vm/nested/orchestrator.cpp ${hvpp}/vm/runtime_parallel.cpp)
if(WINDOWS)
    target_sources(syle_hv PRIVATE ${hvpp}/vm/guest_irq_runtime.cpp)
endif()
if(VCPUS GREATER 1 OR RUNTIME_VCPUS)
    set_property(SOURCE ${nested_context_users} APPEND PROPERTY COMPILE_DEFINITIONS SYLE_GUEST_SMP SYLE_GUEST_VCPU_COUNT=${VCPUS})
    set_property(SOURCE ${hvpp}/vm/ap_runtime.cpp ${hvpp}/vm/ap_instruction_route.cpp
        APPEND PROPERTY COMPILE_DEFINITIONS SYLE_AP_NATIVE_ENTRY)
    if(HOST_PARALLEL AND NOT RUNTIME_VCPUS)
        set_property(SOURCE ${hvpp}/vm/ap_runtime.cpp APPEND PROPERTY COMPILE_DEFINITIONS SYLE_AP_FIXED_GROUP)
    endif()
endif()
if(HOST_PARALLEL)
    target_sources(syle_hv PRIVATE ${hvpp}/hv/host/host_parallel.cpp ${hvpp}/vm/runtime_parallel.cpp)
    set_property(SOURCE ${hvpp}/vm/runtime_parallel.cpp ${hvpp}/mach/firmware_machine.cpp
        APPEND PROPERTY COMPILE_DEFINITIONS SYLE_HOST_PARALLEL)
    if(NESTED)
        set_property(SOURCE ${hvpp}/hv/vmx/nested/vmx_nested_parallel.cpp APPEND PROPERTY COMPILE_DEFINITIONS SYLE_HOST_PARALLEL)
    endif()
    set_property(SOURCE ${nested_context_users} ${hvpp}/hv/host/host_pool.cpp ${hvpp}/hv/host/host_mp.cpp ${hvpp}/hv/vmx/vmx_native.cpp ${hvpp}/hv/vmx/cpu_native.cpp
        ${hvpp}/hv/vmx/cpu_entry.S APPEND PROPERTY COMPILE_DEFINITIONS SYLE_HOST_PARALLEL)
endif()
if(NESTED)
    set_property(SOURCE ${hvpp}/vm/ap_runtime.cpp ${hvpp}/vm/runtime_parallel.cpp
        APPEND PROPERTY COMPILE_DEFINITIONS SYLE_NESTED_VMX)
    target_sources(syle_hv PRIVATE ${hvpp}/hv/vmx/nested/nested_ept_sparse.cpp ${hvpp}/hv/vmx/nested/nested_ept.cpp
        ${hvpp}/hv/vmx/nested/nested_operand.cpp ${hvpp}/hv/vmx/nested/nested_vmx.cpp ${hvpp}/hv/vmx/nested/nested_local_invept.cpp
        ${hvpp}/hv/vmx/nested/vmx_nested_engine.cpp ${hvpp}/hv/vmx/nested/vmx_nested_insn.cpp ${hvpp}/hv/vmx/nested/vmx_nested_vmcs_state.cpp
        ${hvpp}/hv/vmx/nested/vmx_nested_shadow_ept.cpp ${hvpp}/hv/vmx/nested/vmx_nested_parallel.cpp ${hvpp}/hv/vmx/nested/vmx_nested_runtime.cpp
        ${hvpp}/vm/nested/orchestrator.cpp)
    set_property(SOURCE ${host_pool_users} ${hvpp}/vm/guest_control.cpp ${hvpp}/vm/vm.cpp
        ${hvpp}/hv/vmx/nested/nested_vmx.cpp ${hvpp}/hv/vmx/nested/nested_ept.cpp ${hvpp}/hv/vmx/nested/vmx_nested_engine.cpp ${hvpp}/hv/vmx/nested/vmx_nested_insn.cpp ${hvpp}/hv/vmx/nested/vmx_nested_vmcs_state.cpp
        ${hvpp}/hv/vmx/nested/vmx_nested_shadow_ept.cpp ${hvpp}/hv/vmx/nested/vmx_nested_parallel.cpp ${hvpp}/hv/vmx/nested/vmx_nested_runtime.cpp
        ${hvpp}/hv/vmx/nested/vmx_nested_glue.cpp ${hvpp}/vm/nested/orchestrator.cpp
        APPEND PROPERTY COMPILE_DEFINITIONS SYLE_NESTED_VMX)
endif()
if(KERNEL_DEBUG)
    set_property(SOURCE ${hvpp}/hv/native/host_fault.S APPEND PROPERTY COMPILE_DEFINITIONS SYLE_KERNEL_DEBUG)
endif()
foreach(flag TRACE_DISPLAY TRACE_E1_CR8 TRACE_WINDOWS_IPI TRACE_L1_LATENCY)
    if(${flag})
        set_property(SOURCE ${observer} APPEND PROPERTY COMPILE_DEFINITIONS SYLE_${flag})
    endif()
endforeach()
foreach(flag TRACE_L2_CLOCK NESTED_VMX_TIMER)
    if(${flag})
        set_property(SOURCE ${nested_context_users} APPEND PROPERTY COMPILE_DEFINITIONS SYLE_${flag})
    endif()
endforeach()
if(TRACE_E1_CR8)
    set_property(SOURCE ${hvpp}/vm/vcpu/firmware_halt.cpp APPEND PROPERTY COMPILE_DEFINITIONS SYLE_TRACE_E1_CR8)
endif()
if(NESTED_VMX_TIMER)
    set_property(SOURCE ${hvpp}/hv/vmx/nested/nested_vmx.cpp APPEND PROPERTY COMPILE_DEFINITIONS SYLE_NESTED_VMX_TIMER)
endif()

# The C descriptor sees the same build policy as the legacy composition unit.
get_source_file_property(observer_profile ${observer} COMPILE_DEFINITIONS)
set_property(SOURCE ${hv}/mach_profile.c ${hv}/mach_profile_backing.c ${hvpp}/mach/umach_runtime.cpp
    APPEND PROPERTY COMPILE_DEFINITIONS ${observer_profile})
# The root and AP/nested banks have fixed C++ layouts; the C backing
# translation unit alone retains the profile-shaped memory/device banks.
set_property(SOURCE ${hvpp}/mach/umach_runtime.cpp APPEND PROPERTY COMPILE_OPTIONS
    -USYLE_WINDOWS_GUEST -USYLE_WINDOWS_RAM_4G)

# Preserve the BSP trace reserve for profiles with runtime-parallel host APs.
if(RUNTIME_VCPUS AND HOST_PARALLEL)
    set_property(SOURCE ${hvpp}/support/diag.cpp APPEND PROPERTY COMPILE_DEFINITIONS SYLE_DIAG_SMALL_BUFFER)
endif()
if("SYLE_FIRMWARE_CONSOLE_PROBE" IN_LIST observer_profile OR "SYLE_FIRMWARE_DISK_PROBE" IN_LIST observer_profile)
    set_property(SOURCE ${hvpp}/support/diag.cpp APPEND PROPERTY COMPILE_DEFINITIONS SYLE_DIAG_CAPTURE)
endif()

set(machine_runtime ${hvpp}/mach/firmware_machine.cpp)
target_sources(syle_hv PRIVATE ${machine_runtime})
set_property(SOURCE ${machine_runtime} APPEND PROPERTY COMPILE_DEFINITIONS ${observer_profile})
set_property(SOURCE ${machine_runtime} APPEND PROPERTY COMPILE_OPTIONS -USYLE_WINDOWS_GUEST -USYLE_WINDOWS_RAM_4G)
if(WINDOWS)
    set_property(SOURCE ${machine_runtime} APPEND PROPERTY COMPILE_DEFINITIONS SYLE_FWM_EXTENDED_MEMORY)
    if(MEMORY_MIB EQUAL 4096)
        set_property(SOURCE ${machine_runtime} APPEND PROPERTY COMPILE_DEFINITIONS SYLE_FWM_HIGH_MEMORY)
    endif()
endif()

set_property(SOURCE ${hvpp}/vm/firmware_dispatch.cpp ${hvpp}/mach/firmware_dispatch_bind.cpp ${hvpp}/vm/bsp_exits.cpp ${hvpp}/vm/bsp_runtime.cpp
    APPEND PROPERTY COMPILE_DEFINITIONS SYLE_UEFI_BSP_PROVIDER)
