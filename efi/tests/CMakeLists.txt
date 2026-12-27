# These diagnostics share the standalone kernel's small fixed CPU capacity.
# Keep the root-mode VMX variant out of the ordinary capability probe.
add_library(efi_test_core OBJECT EXCLUDE_FROM_ALL
    ${hvpp}/hv/hv.cpp ${hvpp}/hv/domain.cpp ${hvpp}/hv/slat.cpp
    ${hvpp}/vm/vm.cpp ${hvpp}/vm/vmem/vmem.cpp ${hvpp}/vm/vclock.cpp
    ${hvpp}/vm/scheduler.cpp ${hvpp}/vm/vcpu/vcpu.cpp
    ${hvpp}/vm/irq/vtimer.cpp ${hvpp}/vm/irq/vlapic.cpp ${hvpp}/vm/irq/virq.cpp
    ${hvpp}/vm/bus.cpp ${hvpp}/vmm.cpp ${hvpp}/vm/guest_control.cpp
    ${hvpp}/hv/vmx/mtrr_memory.cpp ${kernel}/io/host_context.cpp)
add_library(efi_test_probe OBJECT EXCLUDE_FROM_ALL ${hvpp}/hv/vmx/vmx_probe.cpp)
foreach(obj IN ITEMS efi_test_core efi_test_probe)
    target_link_libraries(${obj} PRIVATE syle_test_flags)
    target_compile_definitions(${obj} PRIVATE SYLE_HOST_CPU_COUNT=4)
endforeach()

set(base $<TARGET_OBJECTS:syle_test_base> $<TARGET_OBJECTS:efi_test_core> ${kernel}/boot/main.cpp)
set(common ${base} $<TARGET_OBJECTS:efi_test_probe>)
syle_efi_loader(test_smoke_loader SMOKE_TEST)
syle_test_image(smoke test_smoke_loader ${common})
target_compile_definitions(kernel_smoke PRIVATE SYLE_HOST_CPU_COUNT=4 SMOKE_TEST)
syle_test_image(vmx test_smoke_loader ${base} ${hvpp}/hv/vmx/vmx_probe.cpp)
target_compile_definitions(kernel_vmx PRIVATE SYLE_HOST_CPU_COUNT=4 SMOKE_TEST VMX_ROOT_TEST)

function(fault_image name vector)
    syle_efi_loader(test_${name}_loader FAULT_TEST=${vector})
    syle_test_image(${name} test_${name}_loader ${common})
    target_compile_definitions(kernel_${name} PRIVATE SYLE_HOST_CPU_COUNT=4 FAULT_TEST=${vector})
endfunction()
fault_image(ud 6)
fault_image(pf 14)
add_custom_target(efi_faults DEPENDS efi_ud efi_pf)

add_custom_target(efi_memory_checks)
foreach(n RANGE 1 5)
    syle_test_image(memory-${n} test_smoke_loader ${common})
    target_compile_definitions(kernel_memory-${n} PRIVATE SYLE_HOST_CPU_COUNT=4 SMOKE_TEST MEMORY_CASE=${n})
    add_dependencies(efi_memory_checks efi_memory-${n})
endforeach()

# Ring3 cases boot a flat .text image linked at zero. The production ELF
# has its own layout and must never substitute for this binary.
add_executable(ring3_flat EXCLUDE_FROM_ALL ${manager}/main.S)
set_target_properties(ring3_flat PROPERTIES LINKER_LANGUAGE CXX OUTPUT_NAME ring3-flat.elf)
target_link_options(ring3_flat PRIVATE -nostdlib -Ttext=0 -e _start)
syle_check_freestanding(ring3_flat)
set(flat_bin "${CMAKE_CURRENT_BINARY_DIR}/mgmt.bin")
add_custom_command(OUTPUT "${flat_bin}"
    COMMAND "${CMAKE_OBJCOPY}" -O binary -j .text $<TARGET_FILE:ring3_flat> "${flat_bin}"
    DEPENDS ring3_flat VERBATIM)
set(embed ${kernel}/arch/x86_64/image.S)
set_source_files_properties("${embed}" PROPERTIES OBJECT_DEPENDS "${flat_bin}")
add_library(ring3_embed OBJECT EXCLUDE_FROM_ALL ${embed} ${kernel}/user/ring3_entry.S)
target_link_libraries(ring3_embed PRIVATE syle_test_flags)
target_compile_definitions(ring3_embed PRIVATE MGMT_IMAGE_BIN="${flat_bin}")

syle_efi_loader(test_ring3_loader RING3_TEST)
function(ring3_image name number)
    syle_test_image(${name} test_ring3_loader ${common} $<TARGET_OBJECTS:ring3_embed> ${kernel}/user/ring3.cpp)
    target_compile_definitions(kernel_${name} PRIVATE SYLE_HOST_CPU_COUNT=4 RING3_TEST RING3_CASE=${number} ${ARGN})
endfunction()
add_custom_target(efi_ring3)
foreach(n RANGE 0 4)
    ring3_image(ring3-${n} ${n})
    add_dependencies(efi_ring3 efi_ring3-${n})
endforeach()
add_custom_target(efi_wx_alias)
foreach(n RANGE 1 3)
    ring3_image(wx-${n} 0 WX_ALIAS_TEST=${n})
    add_dependencies(efi_wx_alias efi_wx-${n})
endforeach()
