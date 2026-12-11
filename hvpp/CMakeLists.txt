# C++ implementation currently links into the existing HV object target.
# C bridges and device/VMX implementations remain in hv during migration.
target_sources(syle_hv PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/hv/hv.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/hv/hvcpu.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/hv/vmx/vmx_backend.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/hv/vmx/vmx_session.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/hv/vmx/ept.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/hv/vmx/mtrr_memory.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/hv/vmx/vmx_probe.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/hv/svm/svm_backend.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/vm.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/irq/vlapic.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/irq/vtimer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/irq/virq.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/vcpu/cpu_model.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/vcpu/exc_unit.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/vcpu/idle_pol.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/vcpu/lapic.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/vcpu/vcpu_interrupts.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vmm/memmgr.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vmm/devmgr.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vmm.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/vclock.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/scheduler.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/exit_dispatch.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/vdev.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/ioapic.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/pci_serial.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/firmware_fwcfg.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/acpi_tables.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/virtio_blk/backend.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/virtio_blk/transport.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/virtio_blk/rw_backend.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/virtio_blk/rw_transport.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/legacy_isa.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/pic/masked.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/pic/master.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/pit/channel0.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/pit/channel2.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/uart/model.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/uart/runtime.cpp
)


if(SYLE_UEFI_RUNTIME)
    # The UEFI source list also registers the unified bus for its standalone image.
    target_sources(syle_hv PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/vm/bus.cpp ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/fw_devs.cpp ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/exit_context.cpp ${CMAKE_CURRENT_SOURCE_DIR}/mach/mach.cpp)
    # Machine assembly and its source-local profile settings are in hv/cmake/uefi_runtime.cmake.
    target_sources(syle_hv PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/support/diag.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/support/compact_trace.cpp)
    target_sources(syle_hv PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/vm/vm_cpu.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/vm/vcpu/vcpu.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/mach/umach_runtime.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/mach/firmware_reports.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/vm/uefi_round_driver.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/vm/uefi_exits.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/vm/ap_runtime.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/vm/bsp_exits.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/vm/bsp_clock.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/vm/hpet_clock.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/vm/vmem/instruction_fetch.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/vm/vmem/execution_sync.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/vm/vcpu/ext/debug_pf.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/legacy_runtime.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/legacy_dispatch.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/hv/host/host_mp.cpp)
endif()

# The pure MOV planner is shared by both the base and full UEFI runtime.
target_sources(syle_hv PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/vm/vmem/guest_mmio_mov.cpp)

if(NESTED AND SYLE_UEFI_RUNTIME)
    target_sources(syle_hv PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/hv/vmx/nested/vmx_nested_context.cpp
        ${CMAKE_CURRENT_SOURCE_DIR}/hv/vmx/nested/vmx_nested_glue.cpp)
endif()
