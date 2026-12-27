# N18–N24 share the firmware loader and the kernel's diagnostic entry point.
syle_efi_loader(loader_smp SMOKE_TEST SMP_TEST)

function(smp_objects target capacity)
    add_library(${target} OBJECT EXCLUDE_FROM_ALL ${ARGN})
    target_link_libraries(${target} PRIVATE syle_test_flags)
    target_compile_definitions(${target} PRIVATE SYLE_HOST_CPU_COUNT=${capacity})
endfunction()

smp_objects(smp_main 4 ${kernel}/boot/main.cpp)
target_compile_definitions(smp_main PRIVATE SMOKE_TEST SMP_TEST)
set(smp_base $<TARGET_OBJECTS:syle_test_base> $<TARGET_OBJECTS:smp_main>)
set(smp_bootstrap ${kernel}/cpu/bootstrap.cpp ${kernel}/cpu/entry.S)

# N18 and N19 use the production CPU service compiled for two CPUs.
smp_objects(smp_cpu 2 ${kernel}/cpu/cpu.cpp ${kernel}/cpu/ap.cpp
    ${kernel}/cpu/workers.cpp ${kernel}/cpu/topology.cpp ${smp_bootstrap})
foreach(name IN ITEMS smp smp-ipi)
    syle_test_image(${name} loader_smp ${smp_base} $<TARGET_OBJECTS:smp_cpu>
        ${kernel}/tests/smp_probe.cpp)
    target_compile_definitions(kernel_${name} PRIVATE SYLE_HOST_CPU_COUNT=2)
endforeach()
target_compile_definitions(kernel_smp-ipi PRIVATE SMP_IPI_TEST)

# The remaining probes share the four-CPU VMX fixture. Only smp.c changes
# across profiles. Keep the experimental driver out of the runtime kernel.
smp_objects(smp_vmx 4 ${hvpp}/hv/vmx/mtrr_memory.cpp smp_vmx.c smp_vmx_cache.cpp
    smp_acpi.c ${smp_bootstrap})
smp_objects(smp_guest 4 smp_guest.c smp_ept.cpp smp_guest_entry.S)
smp_objects(smp_controller 4 shootdown.c)

function(smp_vmx_image name)
    set(objects ${smp_base} $<TARGET_OBJECTS:smp_vmx>)
    if(SMP_GUEST_TEST IN_LIST ARGN)
        list(APPEND objects $<TARGET_OBJECTS:smp_guest>)
    endif()
    if(SMP_CONTROLLER_TEST IN_LIST ARGN)
        list(APPEND objects $<TARGET_OBJECTS:smp_controller>)
    endif()
    syle_test_image(smp-${name} loader_smp ${objects} smp.c)
    target_compile_definitions(kernel_smp-${name} PRIVATE
        SYLE_HOST_CPU_COUNT=4 SMP_IPI_TEST SMP_VMX_TEST ${ARGN})
endfunction()

smp_vmx_image(vmx)
smp_vmx_image(guest SMP_GUEST_TEST)
smp_vmx_image(shootdown SMP_GUEST_TEST SMP_SHOOTDOWN_TEST)
smp_vmx_image(controller SMP_GUEST_TEST SMP_CONTROLLER_TEST)
smp_vmx_image(kick SMP_GUEST_TEST SMP_CONTROLLER_TEST SMP_KICK_TEST)

add_subdirectory(tests)
