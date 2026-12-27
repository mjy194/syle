function(syle_efi_loader target)
    add_executable(${target} EXCLUDE_FROM_ALL
        ${efi}/main.c ${efi}/console.c ${boot}/boot.c ${efi}/menu.c
        ${boot}/config.c ${boot}/firmware_io.c ${boot}/kernel_elf.c)
    target_compile_options(${target} PRIVATE -fpic)
    target_compile_definitions(${target} PRIVATE ${ARGN})
    target_link_options(${target} PRIVATE -nostdlib -znocombreloc -T "${EFI_LIB}/elf_x86_64_efi.lds"
        -shared -Bsymbolic "${EFI_LIB}/crt0-efi-x86_64.o")
    target_link_libraries(${target} PRIVATE freestanding "${EFI_LIB}/libefi.a" "${EFI_LIB}/libgnuefi.a")
    set_target_properties(${target} PROPERTIES
        LINK_DEPENDS "${EFI_LIB}/crt0-efi-x86_64.o;${EFI_LIB}/elf_x86_64_efi.lds")
endfunction()

function(syle_efi_binary loader_target output)
    get_filename_component(dir "${output}" DIRECTORY)
    add_custom_command(OUTPUT "${output}"
        COMMAND "${CMAKE_COMMAND}" -E make_directory "${dir}"
        COMMAND "${CMAKE_OBJCOPY}" -j .rodata -j .text -j .sdata -j .data -j .dynamic
            -j .dynsym -j .rel -j .rela -j .reloc -O efi-app-x86_64 $<TARGET_FILE:${loader_target}> "${output}"
        DEPENDS ${loader_target} VERBATIM)
endfunction()
