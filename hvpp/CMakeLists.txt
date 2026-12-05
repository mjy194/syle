# C++ implementation currently links into the existing HV object target.
# C bridges and device/VMX implementations remain in hv during migration.
target_sources(syle_hv PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/hv/hv.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/hv/passthrough.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/hv/vmx/vmx_backend.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/hv/vmx/ept.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/hv/svm/svm_backend.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/vm.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/vcpu/lapic.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/vcpu/lapic_timer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/vcpu/guest_apic.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/vcpu/lapic_transfer.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/vcpu/vcpu_interrupts.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vmm.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/vclock.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/scheduler.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/exit_dispatch.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/vdev.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/legacy_isa.c
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/pic/masked.c
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/pic/master.c
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/pit/channel0.c
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/pit/channel2.c
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/uart/model.c
    ${CMAKE_CURRENT_SOURCE_DIR}/vm/devices/uart/runtime.c
    ${CMAKE_CURRENT_SOURCE_DIR}/compat/legacy_bridge.cpp
    ${CMAKE_CURRENT_SOURCE_DIR}/compat/device_bridge.cpp)


if(SYLE_UEFI_RUNTIME)
    target_sources(syle_hv PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/vm/uefi_round_driver.cpp)
endif()

# The pure MOV planner is shared by both the base and full UEFI runtime.
target_sources(syle_hv PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/vm/vmem/guest_mmio_mov.cpp)

if(NESTED AND SYLE_UEFI_RUNTIME)
    target_sources(syle_hv PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/hv/vmx/nested/vmx_nested_glue.cpp)
endif()
