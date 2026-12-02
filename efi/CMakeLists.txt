cmake_minimum_required(VERSION 3.20)
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(SyleEFI LANGUAGES C ASM)
endif()

get_filename_component(syle_root "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}")

set(EFI_PREFIX "/usr" CACHE PATH "GNU-EFI installation prefix")
set(EFI_INC "${EFI_PREFIX}/include/efi" CACHE PATH "GNU-EFI headers")
set(EFI_LIB "${EFI_PREFIX}/lib" CACHE PATH "GNU-EFI startup object, linker script and archives")
if(NOT EXISTS "${EFI_INC}/efi.h" OR NOT EXISTS "${EFI_LIB}/crt0-efi-x86_64.o")
    message(FATAL_ERROR "Set EFI_PREFIX (or EFI_INC and EFI_LIB) to an x86-64 GNU-EFI installation")
endif()

# These freestanding images each have their own entry and linker script.
set(CMAKE_LINK_DEPENDS_USE_LINKER FALSE)
set(CMAKE_C_LINK_EXECUTABLE "<CMAKE_LINKER> <LINK_FLAGS> <OBJECTS> -o <TARGET> <LINK_LIBRARIES>")
set(SYLE_SOURCE_DIR "${syle_root}" CACHE PATH "Source tree (M2 uses its prepared platform snapshot)")
set(kernel "${SYLE_SOURCE_DIR}/krnl")
set(hv "${SYLE_SOURCE_DIR}/hv")
set(efi "${SYLE_SOURCE_DIR}/efi/src")
set(boot "${SYLE_SOURCE_DIR}/boot")
set(manager "${SYLE_SOURCE_DIR}/user/mgmt")
set(esp "${PROJECT_BINARY_DIR}/esp")
option(SYLE_M2 "Build the prepared M2 disk profile" OFF)

add_library(freestanding INTERFACE)
target_compile_options(freestanding INTERFACE
    "$<$<COMPILE_LANGUAGE:C>:-ffreestanding;-fshort-wchar;-mno-red-zone;-mgeneral-regs-only;-fno-stack-protector;-fno-stack-check;-fno-asynchronous-unwind-tables;-fno-unwind-tables;-Wall;-Wextra;-Werror;-g;-O1>")
target_include_directories(freestanding INTERFACE "${EFI_INC}" "${EFI_INC}/x86_64" "${EFI_INC}/protocol")

add_executable(loader ${efi}/main.c ${efi}/console.c ${boot}/boot.c ${efi}/menu.c ${boot}/config.c ${boot}/firmware_io.c ${boot}/kernel_elf.c)
target_compile_options(loader PRIVATE -fpic)
target_link_options(loader PRIVATE -nostdlib -znocombreloc -T "${EFI_LIB}/elf_x86_64_efi.lds"
    -shared -Bsymbolic "${EFI_LIB}/crt0-efi-x86_64.o")
target_link_libraries(loader PRIVATE freestanding "${EFI_LIB}/libefi.a" "${EFI_LIB}/libgnuefi.a")
set_target_properties(loader PROPERTIES OUTPUT_NAME stage0.so
    LINK_DEPENDS "${EFI_LIB}/crt0-efi-x86_64.o;${EFI_LIB}/elf_x86_64_efi.lds")

add_library(syle_machine INTERFACE)
target_link_libraries(syle_machine INTERFACE freestanding)
target_compile_options(syle_machine INTERFACE "$<$<COMPILE_LANGUAGE:C>:-fno-pic;-fno-pie;-mcmodel=small;-DSYLE_KERNEL>"
    "$<$<COMPILE_LANGUAGE:ASM>:-g;-fno-pie>")

include("${syle_root}/hv/CMakeLists.txt")
add_executable(syle_kernel)
target_link_libraries(syle_kernel PRIVATE syle_machine syle_hv)
target_link_options(syle_kernel PRIVATE -nostdlib -static -T "${kernel}/link.ld")
set_target_properties(syle_kernel PROPERTIES LINK_DEPENDS "${kernel}/link.ld")

add_executable(syle_manager)
set_target_properties(syle_manager PROPERTIES LINKER_LANGUAGE C LINK_DEPENDS "${manager}/link.ld")
target_link_options(syle_manager PRIVATE -nostdlib -static -T "${manager}/link.ld")

if(SYLE_M2)
    include("${syle_root}/cmake/M2.cmake")
    set(efi_image "${PROJECT_BINARY_DIR}/firmware-disk-BOOTX64.EFI")
else()
    target_sources(syle_kernel PRIVATE
        ${kernel}/memory.c ${kernel}/paging.c ${kernel}/entry.S ${kernel}/runtime.c ${kernel}/host_context.c ${kernel}/firmware_probe_mem.c
        ${efi}/console.c ${kernel}/arch/x86_64/exceptions.c ${kernel}/arch/x86_64/exceptions.S ${kernel}/main.c
        ${kernel}/ring3.c ${kernel}/arch/x86_64/user.S ${kernel}/user_elf.c)
    target_sources(syle_manager PRIVATE ${manager}/main.S)
    set_target_properties(syle_kernel PROPERTIES OUTPUT_NAME krnl.elf RUNTIME_OUTPUT_DIRECTORY "${esp}/syle")
    set_target_properties(syle_manager PROPERTIES OUTPUT_NAME mgmt.elf RUNTIME_OUTPUT_DIRECTORY "${esp}/syle")
    configure_file("${boot}/boot.cfg" "${esp}/syle/boot.cfg" COPYONLY)
    set(efi_image "${esp}/EFI/BOOT/BOOTX64.EFI")
endif()

get_filename_component(efi_dir "${efi_image}" DIRECTORY)
add_custom_command(OUTPUT "${efi_image}"
    COMMAND ${CMAKE_COMMAND} -E make_directory "${efi_dir}"
    COMMAND ${CMAKE_OBJCOPY} -j .rodata -j .text -j .sdata -j .data -j .dynamic
        -j .dynsym -j .rel -j .rela -j .reloc -O efi-app-x86_64 $<TARGET_FILE:loader> "${efi_image}"
    DEPENDS loader VERBATIM)
add_custom_target(image ALL DEPENDS "${efi_image}" syle_kernel syle_manager)
