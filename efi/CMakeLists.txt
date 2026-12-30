cmake_minimum_required(VERSION 3.20)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(SyleEFI LANGUAGES C CXX ASM)
    option(SYLE_BUILD_EFI "Build Syle firmware images" ON)
    if(NOT SYLE_BUILD_EFI)
        message(FATAL_ERROR "Standalone EFI builds require SYLE_BUILD_EFI=ON")
    endif()
endif()

get_filename_component(syle_root "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

# Existing shell drivers export the GNU-EFI paths. Explicit -D options win.
foreach(path IN ITEMS EFI_PREFIX EFI_INC EFI_LIB)
    if(NOT "$ENV{${path}}" STREQUAL "")
        set(${path} "$ENV{${path}}" CACHE PATH "GNU-EFI ${path}")
    endif()
endforeach()
set(EFI_PREFIX "/usr" CACHE PATH "GNU-EFI installation prefix")
set(EFI_INC "${EFI_PREFIX}/include/efi" CACHE PATH "GNU-EFI headers")
set(EFI_LIB "${EFI_PREFIX}/lib" CACHE PATH "GNU-EFI startup object, linker script and archives")
if(NOT EXISTS "${EFI_INC}/efi.h" OR NOT EXISTS "${EFI_LIB}/crt0-efi-x86_64.o")
    message(FATAL_ERROR "Set EFI_PREFIX (or EFI_INC and EFI_LIB) to an x86-64 GNU-EFI installation")
endif()

set(SYLE_SOURCE_DIR "${syle_root}" CACHE PATH "Source tree (M2 uses its prepared platform snapshot)")
set(kernel "${SYLE_SOURCE_DIR}/krnl")
set(hv "${SYLE_SOURCE_DIR}/hv")
set(hvpp "${SYLE_SOURCE_DIR}/hvpp")
set(efi "${SYLE_SOURCE_DIR}/efi/src")
set(boot "${SYLE_SOURCE_DIR}/boot")
set(manager "${SYLE_SOURCE_DIR}/user/mgmt")
set(esp "${PROJECT_BINARY_DIR}/esp")
option(SYLE_UEFI_RUNTIME "Build the UEFI guest runtime disk profile" OFF)
option(SYLE_M2 "Deprecated alias for SYLE_UEFI_RUNTIME" OFF)
if(SYLE_M2)
    set(SYLE_UEFI_RUNTIME ON)
endif()

set(SYLE_HOST_CXX_LINK_EXECUTABLE "${CMAKE_CXX_LINK_EXECUTABLE}")
include("${syle_root}/cmake/Freestanding.cmake")
target_include_directories(freestanding INTERFACE "${EFI_INC}" "${EFI_INC}/x86_64" "${EFI_INC}/protocol")

include("${syle_root}/cmake/efi_image.cmake")
syle_efi_loader(loader)
set_target_properties(loader PROPERTIES OUTPUT_NAME stage0.so)

include("${syle_root}/hv/CMakeLists.txt")

# Independent kernel platform static library: strictly krnl/ production sources
# plus syle_kernel_flags (never links syle_hv, syle_machine, or hvpp/).
add_library(syle_krnl STATIC
    ${kernel}/acpi/acpi.cpp
    ${kernel}/mem/memory.cpp
    ${kernel}/mem/vtd_iommu.cpp
    ${kernel}/paging/paging.cpp
    ${kernel}/boot/entry.S
    ${kernel}/boot/runtime.c
    ${kernel}/boot/firmware_probe_mem.c
    ${kernel}/boot/main.cpp
    ${kernel}/boot/user_elf.c
    ${kernel}/cpu/bootstrap.cpp
    ${kernel}/cpu/entry.S
    ${kernel}/cpu/cpu.cpp
    ${kernel}/cpu/ap.cpp
    ${kernel}/cpu/workers.cpp
    ${kernel}/cpu/topology.cpp
    ${kernel}/cpu/subsystem.cpp
    ${kernel}/cpu/smp_bringup.cpp
    ${kernel}/diag/diag.cpp
    ${kernel}/diag/ckpt.cpp
    ${kernel}/devices/dev.cpp
    ${kernel}/devices/host_block.c
    ${kernel}/devices/host_i8042.cpp
    ${kernel}/devices/host_pointer.cpp
    ${kernel}/devices/virtio_blk/ata_pio.c
    ${kernel}/devices/virtio_blk/xhci_bot.c
    ${kernel}/devices/pci/function.cpp
    ${kernel}/devices/pci/interrupts.cpp
    ${kernel}/devices/pci/dma.cpp
    ${kernel}/devices/pci/diagnostics.cpp
    ${kernel}/devices/pci/reset.cpp
    ${efi}/console.c
    ${kernel}/arch/x86_64/exceptions.c
    ${kernel}/arch/x86_64/exceptions.S
    ${kernel}/user/ring3.cpp
    ${kernel}/user/ring3_entry.S)
target_link_libraries(syle_krnl PRIVATE syle_kernel_flags)
set_source_files_properties(${kernel}/devices/host_block.c PROPERTIES COMPILE_OPTIONS "-Wno-missing-field-initializers")

# Final assembled kernel executable: links upper-layer composition entry,
# hvpp/mach host bridges, syle_hv, and independent syle_krnl static library.
add_executable(syle_kernel
    ${hvpp}/mach/host_boot.cpp
    ${hvpp}/mach/host_mach.cpp
    ${hvpp}/mach/host_smp.cpp
    ${hvpp}/mach/host_mem.cpp
    ${hvpp}/mach/host_devs.cpp
    ${hvpp}/mach/host_pci_vtd.cpp
    ${hvpp}/mach/host_nested.cpp)
target_link_libraries(syle_kernel PRIVATE syle_machine syle_hv syle_krnl)
target_link_options(syle_kernel PRIVATE -nostdlib -static -T "${kernel}/arch/x86_64/link.ld")
set_target_properties(syle_kernel PROPERTIES LINKER_LANGUAGE CXX LINK_DEPENDS "${kernel}/arch/x86_64/link.ld")

add_executable(syle_manager)
target_link_libraries(syle_manager PRIVATE freestanding_cxx)
set_target_properties(syle_manager PROPERTIES LINKER_LANGUAGE CXX LINK_DEPENDS "${manager}/link.ld")
target_link_options(syle_manager PRIVATE -nostdlib -static -T "${manager}/link.ld")

# Both kernels reserve the AP stacks and per-CPU tables in .bss. Keep the
# loader, boot validation and linker in agreement about the in-memory span.
set(kernel_span 67108864)
target_compile_definitions(loader PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:SYLE_KERNEL_MAX_SPAN=${kernel_span}u>")
target_compile_definitions(syle_krnl PRIVATE "$<$<COMPILE_LANGUAGE:C,CXX>:SYLE_KERNEL_MAX_SPAN=${kernel_span}u>")
target_compile_definitions(syle_machine INTERFACE "$<$<COMPILE_LANGUAGE:C,CXX>:SYLE_KERNEL_MAX_SPAN=${kernel_span}u>")
target_link_options(syle_kernel PRIVATE --defsym=syle_kernel_span=${kernel_span})

if(SYLE_UEFI_RUNTIME)
    foreach(path IN ITEMS OVMF_CODE OVMF_VARS)
        set(${path} "$ENV{${path}}" CACHE FILEPATH "Firmware embedded in the Syle runtime")
        if(NOT EXISTS "${${path}}")
            message(FATAL_ERROR "Set ${path} to a matching M2 firmware file")
        endif()
    endforeach()
    include("${syle_root}/cmake/uefi_runtime.cmake")
    set(efi_image "${PROJECT_BINARY_DIR}/firmware-disk-BOOTX64.EFI")
else()
    target_sources(syle_manager PRIVATE ${manager}/main.S)
    set_target_properties(syle_kernel PROPERTIES OUTPUT_NAME krnl.elf RUNTIME_OUTPUT_DIRECTORY "${esp}/syle")
    set_target_properties(syle_manager PROPERTIES OUTPUT_NAME mgmt.elf RUNTIME_OUTPUT_DIRECTORY "${esp}/syle")
    configure_file("${boot}/boot.cfg" "${esp}/syle/boot.cfg" COPYONLY)
    set(efi_image "${esp}/EFI/BOOT/BOOTX64.EFI")
endif()

include("${syle_root}/cmake/krnl_policy.cmake")

# Check the final on-disk ELF after any debug stripping. The linker checks
# the separate in-memory span, which includes .bss and can be much larger.
set(kernel_size_check "${syle_root}/cmake/check_kernel_file.cmake")
set(loader_header "${SYLE_SOURCE_DIR}/include/syle/boot_loader.h")
set_property(TARGET syle_kernel APPEND PROPERTY LINK_DEPENDS "${kernel_size_check}" "${loader_header}")
add_custom_command(TARGET syle_kernel POST_BUILD
    COMMAND "${CMAKE_COMMAND}" "-DELF=$<TARGET_FILE:syle_kernel>" "-DHEADER=${loader_header}"
            -P "${kernel_size_check}" VERBATIM)

syle_check_freestanding(syle_kernel)
syle_check_freestanding(syle_manager)

syle_efi_binary(loader "${efi_image}")
add_custom_target(image ALL DEPENDS "${efi_image}" syle_kernel syle_manager)

# Runtime snapshots omit the diagnostic sources and use different boot policy.
option(SYLE_EFI_TESTS "Enable standalone diagnostic image targets" ON)
if(SYLE_EFI_TESTS AND NOT SYLE_UEFI_RUNTIME)
    include("${syle_root}/cmake/efi_tests.cmake")
endif()
