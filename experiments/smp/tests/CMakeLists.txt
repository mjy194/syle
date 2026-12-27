# Host fixtures need the compiler driver's CRT and sanitizer runtime.
set(CMAKE_CXX_LINK_EXECUTABLE "${SYLE_HOST_CXX_LINK_EXECUTABLE}")

function(smp_host_fixture name)
    set(target host_smp_${name})
    add_executable(${target} EXCLUDE_FROM_ALL ${ARGN})
    set_target_properties(${target} PROPERTIES LINKER_LANGUAGE CXX)
    target_compile_options(${target} PRIVATE -g -Wall -Wextra -Werror -UNDEBUG
        -fsanitize=address,undefined -fno-sanitize-recover=all)
    target_link_options(${target} PRIVATE -no-pie -fsanitize=address,undefined)
    add_custom_target(smp-${name}-test
        COMMAND "${CMAKE_COMMAND}" -E env ASAN_OPTIONS=detect_leaks=0 $<TARGET_FILE:${target}>
        DEPENDS ${target} VERBATIM)
endfunction()

smp_host_fixture(bootstrap ${kernel}/tests/smp_bootstrap.c ${smp_bootstrap})
target_compile_options(host_smp_bootstrap PRIVATE -mgeneral-regs-only)
smp_host_fixture(ept ${kernel}/tests/smp_ept.cpp ../smp_ept.cpp ../smp_vmx_cache.cpp ../smp_guest_entry.S)
add_dependencies(efi_tests host_smp_ept)
if(BUILD_TESTING)
    add_test(NAME efi.smp_ept COMMAND "${CMAKE_COMMAND}" --build "${CMAKE_BINARY_DIR}" --target smp-ept-test)
    set_tests_properties(efi.smp_ept PROPERTIES LABELS "efi;host;cpu;experiment" RESOURCE_LOCK syle_efi TIMEOUT 120)
endif()
