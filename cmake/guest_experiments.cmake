# Standalone payloads only. The original experimental kernels depended on
# retired HV sources. No payload is bundled in the production ESP.
add_custom_target(guest-payloads)

function(syle_guest_payload target filename script)
    add_executable(${target} EXCLUDE_FROM_ALL ${ARGN})
    set_target_properties(${target} PROPERTIES
        OUTPUT_NAME "${filename}.elf" RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}"
        LINKER_LANGUAGE C LINK_DEPENDS "${script}")
    target_compile_options(${target} PRIVATE
        "$<$<COMPILE_LANGUAGE:ASM>:-g;-fno-pie>"
        "$<$<COMPILE_LANGUAGE:C>:-std=c11;-O2;-Wall;-Wextra;-Werror;-ffreestanding;-fpie;-mno-red-zone;-mgeneral-regs-only;-fno-stack-protector;-fno-asynchronous-unwind-tables;-fno-unwind-tables>")
    target_link_options(${target} PRIVATE -nostdlib -static -T "${script}")
    syle_check_freestanding(${target})
    add_dependencies(guest-payloads ${target})
endfunction()

foreach(sample simple uart)
    syle_guest_payload(${sample}-guest-payload ${sample}-guest
        "${SYLE_SOURCE_DIR}/guest/simple/link.ld" "${SYLE_SOURCE_DIR}/guest/${sample}/main.S")
endforeach()

syle_guest_payload(mgmt-guest-lifecycle mgmt-guest-lifecycle
    "${manager}/link.ld" "${manager}/guest_lifecycle.S")

function(syle_guest_manager name source)
    syle_guest_payload(mgmt-guest-${name} mgmt-guest-${name} "${manager}/link.ld"
        "${manager}/guest_${source}_entry.S" "${manager}/guest_${source}.c" ${ARGN})
endfunction()

syle_guest_manager(continuous continuous)
syle_guest_manager(terminal terminal)
syle_guest_manager(ept-probe ept_probe)
syle_guest_manager(shell-probe shell_probe)
syle_guest_manager(resume-probe resume_probe "${manager}/freestanding_mem.c")
syle_guest_manager(clock-pause clock_pause "${manager}/freestanding_mem.c")
syle_guest_manager(baseline-probe shell_probe "${manager}/freestanding_mem.c")
target_compile_options(mgmt-guest-baseline-probe PRIVATE
    "$<$<COMPILE_LANGUAGE:C>:-include;${SYLE_SOURCE_DIR}/guest/linux-baseline/probe-config.h>")

add_dependencies(efi_tests guest-payloads)
