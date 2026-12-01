# M2 firmware disk kernel, in link order. Source-specific definitions follow.
target_sources(syle_kernel PRIVATE
    ${kernel}/guest_control.c
    ${kernel}/vmx_memory.c
    ${kernel}/vmx.c
    ${kernel}/vmx_policy.c
    ${kernel}/memory.c
    ${kernel}/paging.c
    ${kernel}/entry.S
    ${efi}/console.c
    ${kernel}/arch/x86_64/exceptions.c
    ${kernel}/runtime.c
    ${kernel}/arch/x86_64/user.S
    ${kernel}/user_elf.c
    ${kernel}/firmware_probe_mem.c
    ${kernel}/firmware_layout.c
    ${kernel}/firmware_memory.c
    ${kernel}/firmware_vcpu_plan.c
    ${kernel}/firmware_vcpu_host.c
    ${kernel}/linux_vcpu_prepare.c
    ${kernel}/linux_vcpu_host.c
    ${kernel}/linux_vcpu_backend.c
    ${kernel}/linux_vcpu_state.c
    ${kernel}/linux_vcpu_native.c
    ${kernel}/arch/x86_64/linux_exceptions.S
    ${kernel}/linux_vcpu_native.S
    ${kernel}/firmware_lint0_quiet.c
    ${kernel}/firmware_platform_id.c
    ${kernel}/firmware_port92.c
    ${kernel}/firmware_cpuhp_absent.c
    ${kernel}/firmware_cmos_memory.c
    ${kernel}/firmware_fwcfg_target.c
    ${kernel}/firmware_fwcfg_transaction.c
    ${kernel}/firmware_preemption_resume.c
    ${kernel}/firmware_cmos.c
    ${kernel}/linux_rtc.c
    ${kernel}/firmware_active_cpu.c
    ${kernel}/firmware_apic_guard.c
    ${kernel}/firmware_timer_100m.c
    ${kernel}/firmware_timer_100m_mmio.c
    ${kernel}/guest_mmio_mov.c
    ${kernel}/guest_apic.c
    ${kernel}/lapic.c
    ${kernel}/lapic_timer.c
    ${kernel}/firmware_cpu_profile.c
    ${kernel}/linux_pic_mask.c
    ${kernel}/linux_host_clock_hv.c
    ${kernel}/linux_host_clock_native.c
    ${kernel}/firmware_clock_reference_native.c
    ${kernel}/firmware_ovmf_quiet_observe.c
    ${kernel}/firmware_piix_pm.c
    ${kernel}/firmware_pmtimer.c
    ${kernel}/firmware_cache_kvm_native.c
    ${kernel}/firmware_wbinvd.c
    ${kernel}/firmware_tpm_absent.c
    ${kernel}/firmware_tpm_transaction.c
    ${kernel}/firmware_vars_rom.c
    ${kernel}/firmware_dirty_transaction.c
    ${kernel}/firmware_dirty_cas.c
    ${kernel}/firmware_vars_dirty.c
    ${kernel}/firmware_vars_dirty_transaction.c
    ${kernel}/firmware_accessed_cas.c
    ${kernel}/firmware_apic_accessed.c
    ${kernel}/firmware_apic_accessed_transaction.c
    ${kernel}/firmware_apic_svr_dirty.c
    ${kernel}/firmware_apic_svr_dirty_transaction.c
    ${kernel}/firmware_timer_div2to1.c
    ${kernel}/firmware_clock_apic_transaction.c
    ${PROJECT_BINARY_DIR}/fo-rom.S
    ${kernel}/linux_external_irq.c
    ${kernel}/firmware_timer_irq_owner.c
    ${kernel}/firmware_timer_irq_import.c
    ${kernel}/firmware_timer_irq_route.c
    ${kernel}/firmware_timer_irq_session.c
    ${kernel}/firmware_timer_irq_session_import.c
    ${kernel}/firmware_irq_receipt.c
    ${kernel}/firmware_irq_native_evidence.c
    ${kernel}/firmware_timer_irq_delivery.c
    ${kernel}/firmware_irq_window.c
    ${kernel}/firmware_irq_apic.c
    ${kernel}/firmware_irq_cr8.c
    ${kernel}/firmware_irq_cr8_write.c
    ${kernel}/firmware_cpu_mode_de.c
    ${kernel}/firmware_active_cpu_de.c
    ${kernel}/firmware_debug_read.c
    ${kernel}/firmware_observer_compact.c
    ${kernel}/firmware_irq_lvt_same.c
    ${kernel}/firmware_cmos_index_read.c
    ${kernel}/firmware_cmos_rate_same.c
    ${kernel}/firmware_cmos_valid_write.c
    ${kernel}/firmware_cmos_alarm_read.c
    ${kernel}/firmware_fwcfg.c
    ${kernel}/firmware_tsc_read.c
    ${kernel}/firmware_observer_stack.c
    ${kernel}/firmware_pci_probe.c
    ${kernel}/virtio_blk/backend.c
    ${kernel}/virtio_blk/transport.c
    ${kernel}/virtio_blk/firmware_ram_adapter.c
    ${kernel}/firmware_console.c
    ${kernel}/linux_uart.c
    ${kernel}/firmware_halt.c
    ${kernel}/firmware_pause.c
    ${kernel}/firmware_code_rom.c
    ${kernel}/firmware_irq_lvt_mask.c
    ${kernel}/linux_gs_commit.c
    ${kernel}/linux_vcpu_msr.c
    ${kernel}/firmware_boot_cpu.c
    ${kernel}/firmware_cpu_mode.c
    ${kernel}/firmware_mmio_memory.c
    ${kernel}/firmware_active_cpu_tsc.c
    ${kernel}/linux_microcode_model.c
    ${kernel}/linux_cpu_commit.c
    ${kernel}/linux_vcpu_policy.c
    ${kernel}/linux_msr_bank.c
    ${kernel}/firmware_boot_invlpg.c
    ${kernel}/linux_pit2.c
    ${kernel}/linux_sysenter_msr.c
    ${kernel}/firmware_boot_debug.c
    ${kernel}/linux_port80.c
    ${kernel}/linux_pic04_domain.c
    ${kernel}/linux_pic04_runtime.c
    ${kernel}/pic_master_04.c
    ${kernel}/pic_master_04_glue.c
    ${kernel}/pit0.c
    ${kernel}/linux_uart_runtime.c
    ${kernel}/linux_uart_model_io.c
    ${kernel}/guest_wait.c
    ${kernel}/firmware_boot_gp.c
    ${kernel}/virtio_blk/rw_backend.c
    ${kernel}/virtio_blk/rw_transport.c
    ${kernel}/virtio_blk/ata_pio.c
    ${kernel}/virtio_blk/xhci_bot.c
    ${kernel}/vtd_iommu.c
    ${kernel}/pci_passthrough.c
    ${kernel}/main.c
    ${kernel}/ring3.c
    ${PROJECT_BINARY_DIR}/fmg-image.S
    ${kernel}/firmware_ramfb.c
    ${kernel}/ramfb_config.c
    ${kernel}/firmware_display.c
)

set_property(SOURCE
    ${kernel}/runtime.c
    APPEND PROPERTY COMPILE_DEFINITIONS
    SYLE_HOST_UART_INPUT
    SYLE_CONSOLE_SERIAL_DRAIN)

set_property(SOURCE
    ${kernel}/firmware_probe_mem.c
    ${kernel}/firmware_layout.c
    ${kernel}/firmware_memory.c
    ${kernel}/firmware_vcpu_plan.c
    ${kernel}/firmware_vcpu_host.c
    ${kernel}/linux_vcpu_prepare.c
    ${kernel}/linux_vcpu_host.c
    ${kernel}/linux_vcpu_backend.c
    ${kernel}/linux_vcpu_state.c
    ${kernel}/linux_vcpu_native.c
    APPEND PROPERTY COMPILE_DEFINITIONS
    SYLE_FIRMWARE_PROBE)

set_property(SOURCE
    ${kernel}/arch/x86_64/linux_exceptions.S
    APPEND PROPERTY COMPILE_DEFINITIONS
    LINUX_GUEST_PROBE)

set_property(SOURCE
    ${kernel}/firmware_lint0_quiet.c
    ${kernel}/firmware_platform_id.c
    ${kernel}/firmware_port92.c
    ${kernel}/firmware_cpuhp_absent.c
    ${kernel}/firmware_cmos_memory.c
    ${kernel}/firmware_fwcfg_target.c
    ${kernel}/firmware_preemption_resume.c
    ${kernel}/firmware_cmos.c
    ${kernel}/linux_rtc.c
    ${kernel}/firmware_active_cpu.c
    ${kernel}/firmware_apic_guard.c
    ${kernel}/firmware_timer_100m.c
    ${kernel}/firmware_timer_100m_mmio.c
    ${kernel}/guest_mmio_mov.c
    ${kernel}/guest_apic.c
    ${kernel}/lapic.c
    ${kernel}/lapic_timer.c
    ${kernel}/firmware_cpu_profile.c
    ${kernel}/linux_pic_mask.c
    ${kernel}/linux_host_clock_hv.c
    ${kernel}/linux_host_clock_native.c
    ${kernel}/firmware_clock_reference_native.c
    APPEND PROPERTY COMPILE_DEFINITIONS
    SYLE_FIRMWARE_PROBE
    LRTC_FIRMWARE_COLD_BOOT)

set_property(SOURCE
    ${kernel}/firmware_fwcfg_transaction.c
    APPEND PROPERTY COMPILE_DEFINITIONS
    FFC_RAMFB
    SYLE_FIRMWARE_PROBE
    LRTC_FIRMWARE_COLD_BOOT)

set_property(SOURCE
    ${kernel}/firmware_ovmf_quiet_observe.c
    APPEND PROPERTY COMPILE_DEFINITIONS
    SYLE_FIRMWARE_CODE_ROM
    SYLE_FIRMWARE_PAUSE
    SYLE_FIRMWARE_HALT
    SYLE_FIRMWARE_CONSOLE
    SYLE_FIRMWARE_DISK
    SYLE_FIRMWARE_PERSISTENT
    SYLE_FIRMWARE_MANAGED
    SYLE_FIRMWARE_GRAPHICS
    FPM_DELAY_EXIT_CAP=1048576
    SYLE_FIRMWARE_PROBE
    LRTC_FIRMWARE_COLD_BOOT
    SYLE_CACHE_KVM_FIXTURE
    SYLE_FIRMWARE_IRQ_FIXTURE
    SYLE_FPM_SCI_CONTROL)

set_property(SOURCE
    ${kernel}/firmware_piix_pm.c
    ${kernel}/firmware_pmtimer.c
    APPEND PROPERTY COMPILE_DEFINITIONS
    SYLE_FPM_SCI_CONTROL)

set_property(SOURCE
    ${kernel}/firmware_cache_kvm_native.c
    APPEND PROPERTY COMPILE_DEFINITIONS
    SYLE_CACHE_KVM_FIXTURE)

set_property(SOURCE
    ${kernel}/firmware_clock_apic_transaction.c
    APPEND PROPERTY COMPILE_DEFINITIONS
    SYLE_EXPERIMENTAL_DIV2_TO_1)

set_property(SOURCE
    ${kernel}/firmware_fwcfg.c
    APPEND PROPERTY COMPILE_DEFINITIONS
    FFC_RAMFB
    FFC_NO_KERNEL_BLOBS
    FFC_BOOT_MENU_DEFAULT)

set_property(SOURCE
    ${kernel}/firmware_pci_probe.c
    APPEND PROPERTY COMPILE_DEFINITIONS
    FPI_HOSTBRIDGE_READONLY_CONFIG
    FPI_HOSTBRIDGE_ENUM_NO_RESOURCES)

set_property(SOURCE
    ${kernel}/firmware_cpu_mode.c
    ${kernel}/firmware_mmio_memory.c
    ${kernel}/firmware_boot_gp.c
    APPEND PROPERTY COMPILE_DEFINITIONS
    SYLE_FIRMWARE_BOOT_LINUX)

set_property(SOURCE
    ${kernel}/pic_master_04.c
    APPEND PROPERTY COMPILE_DEFINITIONS
    SYLE_PIC_IRQ5)

set_property(SOURCE
    ${kernel}/virtio_blk/ata_pio.c
    APPEND PROPERTY COMPILE_DEFINITIONS
    SYLE_PERSISTENT_KVM_FIXTURE)

set_property(SOURCE
    ${kernel}/main.c
    APPEND PROPERTY COMPILE_DEFINITIONS
    SYLE_FIRMWARE_GRAPHICS
    SYLE_FIRMWARE_PROBE
    SYLE_FIRMWARE_DISK
    SYLE_FIRMWARE_MANAGED)

set_property(SOURCE
    ${kernel}/ring3.c
    APPEND PROPERTY COMPILE_DEFINITIONS
    SYLE_HOST_UART_INPUT
    SYLE_FIRMWARE_MANAGED)

target_include_directories(syle_kernel PRIVATE "${kernel}")
set_source_files_properties(${efi}/main.c PROPERTIES COMPILE_DEFINITIONS SYLE_FIRMWARE_DISK)
target_sources(syle_manager PRIVATE ${manager}/firmware_lifecycle_entry.S ${manager}/firmware_manual.c)
target_compile_options(syle_manager PRIVATE
    "$<$<COMPILE_LANGUAGE:C>:-std=c11;-Os;-Wall;-Wextra;-Werror;-ffreestanding;-fpie;-mno-red-zone;-mgeneral-regs-only;-fno-stack-protector;-fno-asynchronous-unwind-tables;-fno-unwind-tables>"
    "$<$<COMPILE_LANGUAGE:ASM>:-fno-pie>")
set_target_properties(syle_manager PROPERTIES OUTPUT_NAME firmware-mgmt.elf)
set_target_properties(syle_kernel PROPERTIES OUTPUT_NAME krnl-firmware-disk.elf)

# The loader and kernel must agree on the physical span.
if(WINDOWS OR HOST_PARALLEL)
    set(kernel_span 67108864)
else()
    # The embedded firmware and PCI device state outgrew the base 8 MiB window.
    set(kernel_span 16777216)
endif()
foreach(target loader syle_kernel)
    target_compile_definitions(${target} PRIVATE "$<$<COMPILE_LANGUAGE:C>:SYLE_KERNEL_MAX_SPAN=${kernel_span}u>")
endforeach()
target_link_options(syle_kernel PRIVATE --defsym=syle_kernel_span=${kernel_span})
set(observer "${kernel}/firmware_ovmf_quiet_observe.c")
if(WINDOWS)
    target_compile_definitions(syle_kernel PRIVATE "$<$<COMPILE_LANGUAGE:C>:SYLE_M2_WINDOWS>")
    set_property(SOURCE ${kernel}/linux_vcpu_native.S APPEND PROPERTY COMPILE_DEFINITIONS SYLE_M2_WINDOWS)
    target_sources(syle_kernel PRIVATE ${kernel}/ioapic.c)
    if(MEMORY_MIB EQUAL 4096)
        target_compile_definitions(syle_kernel PRIVATE "$<$<COMPILE_LANGUAGE:C>:SYLE_WINDOWS_RAM_4G>")
    endif()
endif()
if(VCPUS GREATER 1 OR RUNTIME_VCPUS)
    set_property(SOURCE ${observer} APPEND PROPERTY COMPILE_DEFINITIONS SYLE_M2_DUAL_VCPU SYLE_M2_VCPU_COUNT=${VCPUS})
endif()
if(HOST_PARALLEL)
    target_compile_definitions(syle_kernel PRIVATE "$<$<COMPILE_LANGUAGE:C>:SYLE_HOST_SMP>")
    set_property(SOURCE ${efi}/main.c ${kernel}/ring3.c ${observer} ${kernel}/linux_vcpu_backend.c
        ${kernel}/linux_vcpu_native.c ${kernel}/linux_vcpu_native.S APPEND PROPERTY COMPILE_DEFINITIONS SYLE_M2_HOST_PARALLEL)
    target_sources(syle_kernel PRIVATE ${kernel}/smp_acpi.c ${kernel}/smp_cpu.c ${kernel}/smp_entry.S)
    if(WINDOWS)
        set_property(SOURCE ${kernel}/main.c APPEND PROPERTY COMPILE_DEFINITIONS SYLE_EARLY_STORAGE_LOG)
    endif()
endif()
if(RUNTIME_VCPUS)
    target_compile_definitions(syle_kernel PRIVATE "$<$<COMPILE_LANGUAGE:C>:SYLE_M2_RUNTIME_SMP>")
    target_compile_definitions(syle_manager PRIVATE "$<$<COMPILE_LANGUAGE:C>:SYLE_M2_RUNTIME_SMP>")
endif()
if(NESTED)
    target_sources(syle_kernel PRIVATE ${kernel}/nested_ept_sparse.c ${kernel}/nested_ept.c
        ${kernel}/nested_operand.c ${kernel}/nested_vmx.c ${kernel}/nested_local_invept.c)
    set_property(SOURCE ${observer} ${kernel}/guest_control.c ${kernel}/nested_vmx.c ${kernel}/nested_ept.c
        ${manager}/firmware_manual.c APPEND PROPERTY COMPILE_DEFINITIONS SYLE_M2_NESTED)
endif()
if(KERNEL_DEBUG)
    target_sources(syle_kernel PRIVATE ${kernel}/kernel_debugger.c)
    target_compile_options(syle_kernel PRIVATE "$<$<COMPILE_LANGUAGE:C>:-fno-omit-frame-pointer;-fno-optimize-sibling-calls>")
    target_compile_definitions(syle_kernel PRIVATE "$<$<COMPILE_LANGUAGE:C>:SYLE_KERNEL_DEBUG>")
    set_property(SOURCE ${kernel}/arch/x86_64/linux_exceptions.S APPEND PROPERTY COMPILE_DEFINITIONS SYLE_KERNEL_DEBUG)
    if(NESTED)
        target_compile_definitions(syle_kernel PRIVATE "$<$<COMPILE_LANGUAGE:C>:SYLE_KERNEL_DEBUG_NESTED>")
    endif()
endif()
foreach(flag TRACE_DISPLAY TRACE_E1_CR8 TRACE_L2_CLOCK TRACE_WINDOWS_IPI TRACE_L1_LATENCY NESTED_VMX_TIMER)
    if(${flag})
        set_property(SOURCE ${observer} APPEND PROPERTY COMPILE_DEFINITIONS SYLE_${flag})
    endif()
endforeach()
if(TRACE_E1_CR8)
    set_property(SOURCE ${kernel}/firmware_halt.c APPEND PROPERTY COMPILE_DEFINITIONS SYLE_TRACE_E1_CR8)
endif()
if(NESTED_VMX_TIMER)
    set_property(SOURCE ${kernel}/nested_vmx.c APPEND PROPERTY COMPILE_DEFINITIONS SYLE_NESTED_VMX_TIMER)
endif()

# Preserve the firmware input contract before embedding the two flash images.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${OVMF_CODE}" "${OVMF_VARS}")
file(SHA256 "${OVMF_CODE}" code_hash)
file(SHA256 "${OVMF_VARS}" vars_hash)
if(NOT code_hash STREQUAL "624e06de18b4fa535e90db7160d00d3d07d206422b89999bf1e27d920264e4e0" OR
   NOT vars_hash STREQUAL "5d2ac383371b408398accee7ec27c8c09ea5b74a0de0ceea6513388b15be5d1e")
    message(FATAL_ERROR "The supplied OVMF inputs do not match the M2 firmware profile")
endif()
configure_file("${CMAKE_CURRENT_LIST_DIR}/fo-rom.S.in" "${PROJECT_BINARY_DIR}/fo-rom.S" @ONLY)
configure_file("${CMAKE_CURRENT_LIST_DIR}/fmg-image.S.in" "${PROJECT_BINARY_DIR}/fmg-image.S" @ONLY)
set_source_files_properties("${PROJECT_BINARY_DIR}/fo-rom.S" PROPERTIES OBJECT_DEPENDS "${OVMF_CODE};${OVMF_VARS}")
set_source_files_properties("${PROJECT_BINARY_DIR}/fmg-image.S" PROPERTIES OBJECT_DEPENDS "${PROJECT_BINARY_DIR}/firmware-mgmt.elf")
add_dependencies(syle_kernel syle_manager)
add_custom_command(TARGET syle_kernel POST_BUILD
    COMMAND ${CMAKE_OBJCOPY} --only-keep-debug $<TARGET_FILE:syle_kernel> "${PROJECT_BINARY_DIR}/krnl-firmware-disk.elf.debug"
    COMMAND ${CMAKE_OBJCOPY} --strip-debug $<TARGET_FILE:syle_kernel>
    BYPRODUCTS "${PROJECT_BINARY_DIR}/krnl-firmware-disk.elf.debug" VERBATIM)
