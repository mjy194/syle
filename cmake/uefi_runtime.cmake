# M2 firmware disk kernel, in link order. Source-specific definitions follow.
target_sources(syle_kernel PRIVATE
    ${kernel}/acpi/acpi.cpp
    ${kernel}/mem/memory.cpp
    ${kernel}/mem/vtd_iommu.cpp
    ${kernel}/paging/paging.cpp
    ${kernel}/boot/entry.S
    ${efi}/console.c
    ${kernel}/arch/x86_64/exceptions.c
    ${kernel}/arch/x86_64/exceptions.S
    ${kernel}/boot/runtime.c
    ${kernel}/cpu/cpu.cpp
    ${kernel}/cpu/ap.cpp
    ${kernel}/cpu/workers.cpp
    ${kernel}/cpu/topology.cpp
    ${kernel}/cpu/subsystem.cpp
    ${kernel}/cpu/smp_bringup.cpp
    ${kernel}/diag/diag.cpp
    ${kernel}/diag/ckpt.cpp
    ${kernel}/devices/dev.cpp
    ${kernel}/user/ring3_entry.S
    ${kernel}/boot/user_elf.c
    ${kernel}/boot/firmware_probe_mem.c
    ${kernel}/devices/host_block.c
    ${kernel}/devices/host_pointer.cpp
    ${kernel}/devices/host_i8042.cpp
    ${kernel}/devices/virtio_blk/ata_pio.c
    ${kernel}/devices/virtio_blk/xhci_bot.c
    ${kernel}/boot/main.cpp
    ${hvpp}/mach/host_mach.cpp
    ${hvpp}/mach/host_smp.cpp
    ${hvpp}/mach/host_mem.cpp
    ${hvpp}/mach/host_devs.cpp
    ${hvpp}/mach/host_pci_vtd.cpp
    ${hvpp}/mach/host_nested.cpp
    ${kernel}/user/ring3.cpp
    ${PROJECT_BINARY_DIR}/fo-rom.S
    ${PROJECT_BINARY_DIR}/fmg-image.S
)
set_source_files_properties(${kernel}/devices/host_block.c PROPERTIES COMPILE_OPTIONS "-Wno-missing-field-initializers")

set_property(SOURCE
    ${kernel}/boot/runtime.c
    ${kernel}/diag/diag.cpp
    ${kernel}/devices/dev.cpp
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

# Legacy build options supply loader defaults. The management ELF and kernel
# contain the same execution paths for single, pair and pool boots.
set(default_menu 0)
set(default_hosts 1)
set(default_b 0)
set(default_c 0)
option(SYLE_PERF "Collect per-vCPU VMX and host timings" OFF)
if(SYLE_PERF)
    target_compile_definitions(syle_machine INTERFACE "$<$<COMPILE_LANGUAGE:CXX>:SYLE_PERF>")
endif()
if(NOT DEFINED VCPUS)
    set(VCPUS 1)
endif()
if(NOT VCPUS MATCHES "^[1-9][0-9]?[0-9]?$" OR VCPUS GREATER 128)
    message(FATAL_ERROR "VCPUS must be in 1..128")
endif()
if(HOST_PARALLEL)
    set(default_hosts 0)
endif()
if(VM_POOL)
    if(NOT MULTI_VM OR NOT HOST_PARALLEL OR DOMAIN_PROBE OR RUNTIME_VCPUS OR
       NOT POOL_HOSTS MATCHES "^[1-4]$" OR NOT VCPUS MATCHES "^[1-4]$" OR
       NOT POOL_B MATCHES "^[1-4]$" OR NOT POOL_C MATCHES "^[0-4]$" OR
       VCPUS GREATER POOL_HOSTS OR POOL_B GREATER POOL_HOSTS OR POOL_C GREATER POOL_HOSTS)
        message(FATAL_ERROR "Invalid VM pool topology")
    endif()
    set(default_menu 3)
    set(default_hosts ${POOL_HOSTS})
    set(default_b ${POOL_B})
    set(default_c ${POOL_C})
elseif(MULTI_VM)
    if(DOMAIN_PROBE OR RUNTIME_VCPUS OR NOT VCPUS EQUAL 1 OR (WINDOWS AND NESTED))
        message(FATAL_ERROR "MULTI_VM requires one fixed vCPU per VM, no domain probe and no Nested Windows")
    endif()
    set(default_menu 2)
    set(default_b 1)
    if(HOST_PARALLEL)
        set(default_hosts 2)
    endif()
elseif(RUNTIME_VCPUS)
    set(default_menu 1)
elseif(DOMAIN_PROBE)
    set(default_hosts 2)
endif()
target_compile_definitions(loader PRIVATE SYLE_UEFI_RUNTIME_PROFILE
    SYLE_DEFAULT_MENU=${default_menu}u SYLE_DEFAULT_HOSTS=${default_hosts}u
    SYLE_DEFAULT_A=${VCPUS}u SYLE_DEFAULT_B=${default_b}u SYLE_DEFAULT_C=${default_c}u)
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
if(WINDOWS)
    target_sources(syle_kernel PRIVATE ${kernel}/diag/crash_log.cpp)
    set_property(SOURCE ${kernel}/boot/main.cpp APPEND PROPERTY COMPILE_DEFINITIONS SYLE_EARLY_STORAGE_LOG)
    set_property(SOURCE ${kernel}/devices/virtio_blk/ata_pio.c APPEND PROPERTY COMPILE_DEFINITIONS SYLE_ATA_PIIX_DMA)
endif()
if(DOMAIN_PROBE)
    if(NOT HOST_PARALLEL OR NOT NESTED OR WINDOWS OR RUNTIME_VCPUS OR NOT VCPUS EQUAL 1)
        message(FATAL_ERROR "DOMAIN_PROBE requires the fixed single-vCPU Nested Linux profile on an SMP host")
    endif()
    set(probe_dir "${CMAKE_CURRENT_LIST_DIR}/../experiments/m4-linux-kvm")
    target_sources(syle_kernel PRIVATE "${probe_dir}/domain-guest.S")
    set_property(SOURCE ${efi}/main.c ${hvpp}/mach/host_mach.cpp
        APPEND PROPERTY COMPILE_DEFINITIONS SYLE_DOMAIN_PROBE)
    set_property(SOURCE ${hvpp}/mach/host_mach.cpp APPEND PROPERTY INCLUDE_DIRECTORIES "${probe_dir}")
endif()
if(NESTED)
    target_compile_definitions(syle_machine INTERFACE "$<$<COMPILE_LANGUAGE:C,CXX>:SYLE_NESTED_VMX>")
    set_property(SOURCE ${manager}/firmware_manual.c APPEND PROPERTY COMPILE_DEFINITIONS SYLE_NESTED_VMX)
endif()
if(NESTED_VMX_TIMER)
    target_compile_definitions(syle_machine INTERFACE "$<$<COMPILE_LANGUAGE:C,CXX>:SYLE_NESTED_VMX_TIMER>")
endif()
if(KERNEL_DEBUG)
    target_sources(syle_kernel PRIVATE ${kernel}/diag/kernel_debugger.c ${kernel}/diag/kernel_debug_break.S)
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
