# M2 firmware disk kernel, in link order. Source-specific definitions follow.
target_sources(syle_kernel PRIVATE
    ${kernel}/mem/memory.cpp
    ${kernel}/paging/paging.cpp
    ${kernel}/boot/entry.S
    ${efi}/console.c
    ${kernel}/arch/x86_64/exceptions.c
    ${kernel}/arch/x86_64/exceptions.S
    ${kernel}/io/runtime.c
    ${kernel}/io/host_context.cpp
    ${kernel}/paging/page.cpp
    ${kernel}/cpu/cpu.cpp
    ${kernel}/cpu/ap.cpp
    ${kernel}/cpu/workers.cpp
    ${kernel}/cpu/cpu_topology.cpp
    ${kernel}/user/ring3_entry.S
    ${kernel}/boot/user_elf.c
    ${kernel}/boot/firmware_probe_mem.c
    ${kernel}/devices/host_block.c
    ${kernel}/devices/host_pointer.cpp
    ${kernel}/devices/host_i8042.cpp
    ${kernel}/devices/virtio_blk/ata_pio.c
    ${kernel}/devices/virtio_blk/xhci_bot.c
    ${kernel}/devices/vtd_iommu.cpp
    ${kernel}/boot/main.cpp
    ${kernel}/hv_host_mach.cpp
    ${kernel}/hv_host_smp.cpp
    ${kernel}/hv_host_mem.cpp
    ${kernel}/hv_host_devs.cpp
    ${kernel}/hv_host_pci_vtd.cpp
    ${kernel}/hv_host_nested.cpp
    ${kernel}/user/ring3.cpp
    ${PROJECT_BINARY_DIR}/fo-rom.S
    ${PROJECT_BINARY_DIR}/fmg-image.S
)
set_source_files_properties(${kernel}/devices/host_block.c PROPERTIES COMPILE_OPTIONS "-Wno-missing-field-initializers")

set_property(SOURCE
    ${kernel}/io/runtime.c
    APPEND PROPERTY COMPILE_DEFINITIONS
    SYLE_HOST_UART_INPUT
    SYLE_CONSOLE_SERIAL_DRAIN)

set_property(SOURCE
    ${kernel}/boot/firmware_probe_mem.c
    APPEND PROPERTY COMPILE_DEFINITIONS
    SYLE_FIRMWARE_PROBE)

target_compile_definitions(syle_machine INTERFACE
    "$<$<COMPILE_LANGUAGE:C,CXX>:SYLE_UEFI_ROM_EMBEDDED>")

set_property(SOURCE
    ${kernel}/boot/main.cpp
    APPEND PROPERTY COMPILE_DEFINITIONS
    SYLE_FIRMWARE_GRAPHICS
    SYLE_FIRMWARE_DISK
    SYLE_FIRMWARE_PROBE
    SYLE_FIRMWARE_MANAGED)

set_property(SOURCE
    ${kernel}/user/ring3.cpp
    APPEND PROPERTY COMPILE_DEFINITIONS
    SYLE_HOST_UART_INPUT
    SYLE_FIRMWARE_MANAGED)

target_include_directories(syle_kernel PRIVATE "${kernel}")
set_source_files_properties(${efi}/main.c PROPERTIES COMPILE_DEFINITIONS SYLE_FIRMWARE_DISK)
target_sources(syle_manager PRIVATE ${manager}/firmware_lifecycle_entry.S ${manager}/firmware_manual.c)
target_compile_options(syle_manager PRIVATE
    "$<$<COMPILE_LANGUAGE:C>:-std=c11>"
    "$<$<COMPILE_LANGUAGE:C,CXX>:-Os;-Wall;-Wextra;-Werror;-ffreestanding;-fpie;-mno-red-zone;-mgeneral-regs-only;-fno-stack-protector;-fno-asynchronous-unwind-tables;-fno-unwind-tables>"
    "$<$<COMPILE_LANGUAGE:ASM>:-fno-pie>")
set_target_properties(syle_manager PROPERTIES OUTPUT_NAME firmware-mgmt.elf)
set_target_properties(syle_kernel PROPERTIES OUTPUT_NAME krnl-firmware-disk.elf)

# The loader and kernel must agree on the physical span.
if(VM_POOL)
    if(NOT MULTI_VM OR NOT HOST_PARALLEL OR DOMAIN_PROBE OR RUNTIME_VCPUS OR
       NOT POOL_HOSTS MATCHES "^[2-4]$" OR NOT VCPUS MATCHES "^[1-4]$" OR
       NOT POOL_B MATCHES "^[1-4]$" OR NOT POOL_C MATCHES "^[0-4]$" OR
       VCPUS GREATER POOL_HOSTS OR POOL_B GREATER POOL_HOSTS OR POOL_C GREATER POOL_HOSTS)
        message(FATAL_ERROR "Invalid VM pool topology")
    endif()
    target_compile_definitions(loader PRIVATE SYLE_VM_POOL)
    target_compile_definitions(syle_machine INTERFACE SYLE_VM_POOL SYLE_POOL_B=${POOL_B}u SYLE_POOL_C=${POOL_C}u SYLE_POOL_HOSTS=${POOL_HOSTS}u)
    target_compile_definitions(syle_manager PRIVATE SYLE_VM_POOL SYLE_POOL_C=${POOL_C}u)
endif()
if(MULTI_VM)
    if(NOT VM_POOL AND (DOMAIN_PROBE OR RUNTIME_VCPUS OR NOT VCPUS EQUAL 1 OR (WINDOWS AND NESTED)))
        message(FATAL_ERROR "MULTI_VM requires one fixed vCPU per VM, no domain probe and no Nested Windows")
    endif()
    target_compile_definitions(loader PRIVATE SYLE_MULTI_VM)
    target_compile_definitions(syle_machine INTERFACE SYLE_MULTI_VM)
    target_compile_definitions(syle_manager PRIVATE SYLE_MULTI_VM)
endif()
if(WINDOWS OR HOST_PARALLEL OR MULTI_VM)
    set(kernel_span 67108864)
else()
    # The embedded firmware and PCI device state outgrew the base 8 MiB window.
    set(kernel_span 16777216)
endif()
target_compile_definitions(loader PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:SYLE_KERNEL_MAX_SPAN=${kernel_span}u>")
target_compile_definitions(syle_machine INTERFACE "$<$<COMPILE_LANGUAGE:C,CXX>:SYLE_KERNEL_MAX_SPAN=${kernel_span}u>")
target_link_options(syle_kernel PRIVATE --defsym=syle_kernel_span=${kernel_span})
if(DEFINED VCPUS)
    target_compile_definitions(syle_machine INTERFACE "$<$<COMPILE_LANGUAGE:C,CXX>:SYLE_GUEST_VCPUS=${VCPUS}u>")
endif()
if(WINDOWS)
    if(DEFINED MEMORY_MIB)
        target_compile_definitions(syle_machine INTERFACE "$<$<COMPILE_LANGUAGE:C,CXX>:SYLE_GUEST_MEMORY_MIB=${MEMORY_MIB}u>")
    endif()
    target_compile_definitions(syle_machine INTERFACE "$<$<COMPILE_LANGUAGE:C,CXX>:SYLE_NESTED_EXTENDED_PROFILE=1>")
    target_compile_definitions(syle_machine INTERFACE "$<$<COMPILE_LANGUAGE:C,CXX>:SYLE_WINDOWS_GUEST>")
    if(MEMORY_MIB EQUAL 4096)
        target_compile_definitions(syle_machine INTERFACE "$<$<COMPILE_LANGUAGE:C,CXX>:SYLE_WINDOWS_RAM_4G>")
    endif()
endif()
if(HOST_PARALLEL)
    target_compile_definitions(syle_machine INTERFACE "$<$<COMPILE_LANGUAGE:C,CXX>:SYLE_HOST_SMP>")
    set_property(SOURCE ${efi}/main.c ${kernel}/user/ring3.cpp APPEND PROPERTY COMPILE_DEFINITIONS SYLE_HOST_PARALLEL)
    target_sources(syle_kernel PRIVATE ${kernel}/cpu/smp_cpu.cpp ${kernel}/cpu/smp_entry.S)
    if(WINDOWS)
        set_property(SOURCE ${kernel}/boot/main.cpp APPEND PROPERTY COMPILE_DEFINITIONS SYLE_EARLY_STORAGE_LOG)
    endif()
endif()
if(DOMAIN_PROBE)
    if(NOT HOST_PARALLEL OR NOT NESTED OR WINDOWS OR RUNTIME_VCPUS OR NOT VCPUS EQUAL 1)
        message(FATAL_ERROR "DOMAIN_PROBE requires the fixed single-vCPU Nested Linux profile on an SMP host")
    endif()
    set(probe_dir "${CMAKE_CURRENT_LIST_DIR}/../experiments/m4-linux-kvm")
    target_sources(syle_kernel PRIVATE "${probe_dir}/domain-guest.S")
    set_property(SOURCE ${kernel}/hv_host_mach.cpp APPEND PROPERTY COMPILE_DEFINITIONS SYLE_DOMAIN_PROBE)
    set_property(SOURCE ${kernel}/hv_host_mach.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${probe_dir}")
endif()
if(RUNTIME_VCPUS)
    target_compile_definitions(syle_machine INTERFACE "$<$<COMPILE_LANGUAGE:C,CXX>:SYLE_RUNTIME_SMP>")
    target_compile_definitions(syle_manager PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:SYLE_RUNTIME_SMP>")
endif()
if(NESTED)
    target_compile_definitions(syle_machine INTERFACE "$<$<COMPILE_LANGUAGE:C,CXX>:SYLE_NESTED_VMX>")
    set_property(SOURCE ${manager}/firmware_manual.c APPEND PROPERTY COMPILE_DEFINITIONS SYLE_NESTED_VMX)
endif()
if(NESTED_VMX_TIMER)
    target_compile_definitions(syle_machine INTERFACE "$<$<COMPILE_LANGUAGE:C,CXX>:SYLE_NESTED_VMX_TIMER>")
endif()
if(KERNEL_DEBUG)
    target_sources(syle_kernel PRIVATE ${kernel}/io/kernel_debugger.c ${kernel}/io/kernel_debug_break.S)
    target_compile_options(syle_machine INTERFACE "$<$<COMPILE_LANGUAGE:C,CXX>:-fno-omit-frame-pointer;-fno-optimize-sibling-calls>")
    target_compile_definitions(syle_machine INTERFACE "$<$<COMPILE_LANGUAGE:C,CXX,ASM>:SYLE_KERNEL_DEBUG>")
    if(NESTED)
        target_compile_definitions(syle_machine INTERFACE "$<$<COMPILE_LANGUAGE:C,CXX>:SYLE_KERNEL_DEBUG_NESTED>")
    endif()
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
