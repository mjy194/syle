add_library(syle_test_flags INTERFACE)
target_link_libraries(syle_test_flags INTERFACE syle_kernel_flags)

add_library(syle_test_base OBJECT EXCLUDE_FROM_ALL
    ${kernel}/acpi/acpi.cpp
    ${kernel}/mem/memory.cpp ${kernel}/paging/paging.cpp ${kernel}/diag/diag.cpp
    ${kernel}/boot/entry.S ${kernel}/boot/runtime.c ${kernel}/boot/firmware_probe_mem.c
    ${efi}/console.c ${kernel}/arch/x86_64/exceptions.c ${kernel}/arch/x86_64/exceptions.S)
target_link_libraries(syle_test_base PRIVATE syle_test_flags)
target_compile_definitions(syle_test_base PRIVATE SYLE_HOST_CPU_COUNT=4)
target_compile_options(syle_test_base PRIVATE "$<$<COMPILE_LANGUAGE:C>:-fno-builtin>")

function(syle_test_image name loader_target)
    set(dir "${CMAKE_BINARY_DIR}/${name}-esp")
    set(binary "${dir}/EFI/BOOT/BOOTX64.EFI")
    syle_efi_binary(${loader_target} "${binary}")
    set(target kernel_${name})
    add_executable(${target} EXCLUDE_FROM_ALL ${ARGN})
    target_link_libraries(${target} PRIVATE syle_test_flags)
    target_link_options(${target} PRIVATE -nostdlib -static -T "${kernel}/arch/x86_64/link.ld")
    set_target_properties(${target} PROPERTIES LINKER_LANGUAGE CXX LINK_DEPENDS "${kernel}/arch/x86_64/link.ld"
        RUNTIME_OUTPUT_DIRECTORY "${dir}/syle" OUTPUT_NAME krnl.elf)
    syle_check_freestanding(${target})
    add_custom_target(efi_${name} DEPENDS "${binary}" ${target})
    add_dependencies(efi_tests efi_${name})
endfunction()

add_custom_target(efi_tests DEPENDS image)
add_subdirectory(tests)
add_subdirectory("${syle_root}/experiments/smp" "${CMAKE_CURRENT_BINARY_DIR}/smp")
include("${syle_root}/cmake/guest_experiments.cmake")
if(SYLE_LINK_PROOF)
    include("${syle_root}/tests/virtio_ro/link_proof.cmake")
endif()

option(SYLE_QEMU_TESTS "Register OVMF/TCG boot tests with CTest" OFF)
if(BUILD_TESTING)
    function(syle_efi_test name label interpreter script)
        add_test(NAME efi.${name} COMMAND ${interpreter} "${syle_root}/efi/tests/${script}" ${ARGN})
        # Each script can build its own prerequisites. Serialize access to the
        # Ninja tree, QMP ports, NVRAM copies and serial logs.
        set_tests_properties(efi.${name} PROPERTIES LABELS "efi;${label}"
            RESOURCE_LOCK syle_efi TIMEOUT 900
            ENVIRONMENT "SYLE_BUILD_DIR=${CMAKE_BINARY_DIR};PYTHONDONTWRITEBYTECODE=1")
    endfunction()
    syle_efi_test(build_cache build python3 build_cache.py)
    syle_efi_test(ms01_efi_paths build python3 ms01_efi_paths.py)
    foreach(sample IN ITEMS simple uart)
        syle_efi_test(${sample}_payload elf bash simple_guest_payload.sh ${sample})
    endforeach()
    if(SYLE_QEMU_TESTS)
        foreach(name IN ITEMS smoke ring3 smp smp-ipi vmx smp-vmx smp-guest smp-shootdown smp-controller smp-kick)
            syle_efi_test(${name} tcg bash ${name}.sh)
        endforeach()
        foreach(name IN ITEMS display_faults kernel_memory wx_alias boot_chain high_memory)
            syle_efi_test(${name} tcg python3 ${name}.py)
        endforeach()
    endif()
endif()
