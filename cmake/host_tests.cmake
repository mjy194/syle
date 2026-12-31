# Linux host contracts. Keep the firmware build independent of host sanitizers.
function(syle_host_test name labels)
    add_test(NAME host.${name} COMMAND ${ARGN})
    set_tests_properties(host.${name} PROPERTIES
        LABELS "host;${labels}"
        WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
        ENVIRONMENT "ASAN_OPTIONS=${host_asan};PYTHONDONTWRITEBYTECODE=1")
endfunction()

set(host_asan "$ENV{ASAN_OPTIONS}")
if(NOT host_asan)
    set(host_asan detect_leaks=0)
endif()

# Tests which were compiled inline by the old aggregate script. One fixture
# avoids competing Ninja processes during parallel CTest runs after configure.
add_executable(host_cpu_pool EXCLUDE_FROM_ALL hvpp/tests/cpu_pool.cpp)
add_executable(host_vmm_control_plane EXCLUDE_FROM_ALL
    hvpp/tests/vmm_control_plane.cpp
    hvpp/vmm.cpp
    hvpp/vmm_memory.cpp
    hvpp/vmm/quota.cpp
    hvpp/vmm/admit.cpp
    hvpp/vmm/assembly.cpp
    hvpp/hv/hv.cpp
    hvpp/hv/domain.cpp
    hvpp/hv/slat.cpp
    hvpp/vm/vm.cpp
    hvpp/vm/pc_board.cpp
    hvpp/vm/scheduler.cpp
    hvpp/vm/bus.cpp
    hvpp/vm/devices/fw_devs.cpp
    hvpp/vm/vcpu/vcpu.cpp
    hvpp/vm/vmem/vmem.cpp
    hvpp/vm/irq/virq.cpp
    hvpp/vm/irq/vlapic.cpp
    hvpp/vm/irq/vtimer.cpp
    hvpp/vm/vclock.cpp)
target_include_directories(host_vmm_control_plane PRIVATE include hvpp)
add_executable(host_virtio_irq EXCLUDE_FROM_ALL krnl/tests/virtio_irq.cpp
    hvpp/vm/devices/virtio_blk/transport.cpp hvpp/vm/devices/virtio_blk/backend.cpp)
add_library(host_uart_model OBJECT EXCLUDE_FROM_ALL hvpp/vm/devices/uart/model.cpp)
# Pass only the object files to the C linker. Adding the C++ model as a
# source would make CMake silently add libstdc++ to this C ABI check.
add_executable(host_uart EXCLUDE_FROM_ALL krnl/tests/linux_uart.c)
add_dependencies(host_uart host_uart_model)
target_link_libraries(host_uart PRIVATE $<TARGET_OBJECTS:host_uart_model>)
foreach(target IN ITEMS host_cpu_pool host_vmm_control_plane host_virtio_irq host_uart_model host_uart)
    target_compile_options(${target} PRIVATE -Wall -Wextra -Werror -UNDEBUG -fsanitize=address,undefined
        $<$<COMPILE_LANGUAGE:CXX>:-std=c++20>)
endforeach()
foreach(target IN ITEMS host_cpu_pool host_vmm_control_plane host_virtio_irq)
    target_compile_options(${target} PRIVATE -fno-sanitize-recover=all)
endforeach()
foreach(target IN ITEMS host_uart_model host_uart)
    target_include_directories(${target} PRIVATE krnl hv hvpp include)
    target_compile_options(${target} PRIVATE -g)
endforeach()
target_compile_options(host_uart PRIVATE -std=c11)
target_compile_options(host_uart_model PRIVATE -ffreestanding -fno-exceptions -fno-rtti)
foreach(target IN ITEMS host_cpu_pool host_vmm_control_plane host_virtio_irq host_uart)
    target_link_options(${target} PRIVATE -fsanitize=address,undefined)
endforeach()
if(SYLE_BUILD_EFI)
    add_custom_target(host_contracts)
else()
    add_custom_target(host_contracts ALL)
endif()
add_dependencies(host_contracts host_cpu_pool host_vmm_control_plane host_virtio_irq host_uart)
syle_host_test(build build "${CMAKE_COMMAND}" --build "${PROJECT_BINARY_DIR}" --target host_contracts)
set_tests_properties(host.build PROPERTIES FIXTURES_SETUP host_binaries RESOURCE_LOCK syle_efi)
syle_host_test(cpu_pool "cpu;vmm" host_cpu_pool)
syle_host_test(vmm_control_plane "vmm;control" host_vmm_control_plane)
syle_host_test(virtio_irq "vm;device" host_virtio_irq)
syle_host_test(uart_model "abi;device" host_uart)
set_tests_properties(host.cpu_pool host.vmm_control_plane host.virtio_irq host.uart_model PROPERTIES FIXTURES_REQUIRED host_binaries)

syle_host_test(arch_closure "architecture;hv;vm" sh hv/tests/arch_closure.sh)
syle_host_test(hv_core_design "architecture;hv" sh hv/tests/hv_core_design.sh)
syle_host_test(vm_perf "performance;kernel" sh krnl/tests/vm_perf.sh)
syle_host_test(hv_core_perf "performance;hv" "${CMAKE_COMMAND}" -E env
    "CXX=${CMAKE_CXX_COMPILER} -DSYLE_PERF" sh hv/tests/hv_core_design.sh)
syle_host_test(vmx_entry_state hv sh hv/tests/vmx_entry_state.sh)
syle_host_test(session_sharing hv sh hv/tests/session_sharing.sh)
syle_host_test(nested_lifetime "hv;nested" sh hv/tests/nested_lifetime.sh)
syle_host_test(hvm_scalar_io "hv;vm" sh hv/tests/hvm_scalar_io.sh)
syle_host_test(hvm_memory_boundary "hv;memory" sh hv/tests/hvm_scalar_io.sh memory-boundary)
syle_host_test(hvm_native_turns hv sh hv/tests/hvm_scalar_io.sh vmx-native-turns)
syle_host_test(domain_stress "hv;vm" sh hv/tests/domain_stress.sh)
syle_host_test(multi_vm "vm;vmm" sh hv/tests/multi_vm.sh)
syle_host_test(umach_rollback vmm sh hv/tests/umach_rollback.sh)
syle_host_test(migration "hv;cpu" sh hv/tests/migration.sh)
syle_host_test(check_pool "vmm;management" python3 -B experiments/m6-smp/test-check-pool.py)
syle_host_test(host_mem_domains "kernel;memory" sh krnl/tests/host_mem_domains.sh)
syle_host_test(host_mach_rollback "kernel;vmm" sh krnl/tests/host_mach_rollback.sh)
syle_host_test(vm_io_contracts "vm;device" sh hv/tests/vm_io_contracts.sh)

syle_host_test(guest_control "kernel;vmm" sh krnl/tests/guest_control.sh)
foreach(test IN ITEMS host_ap cpu_ap cpu_workers host_smp_topology)
    syle_host_test(${test} "kernel;cpu" sh krnl/tests/${test}.sh)
endforeach()
syle_host_test(hv_host_lifetime "kernel;cpu;hv" sh krnl/tests/hv_host_lifetime.sh)
syle_host_test(smp_models "cpu;experiment" sh experiments/smp/test.sh)
syle_host_test(memory_model "kernel;memory" sh krnl/tests/memory_model.sh)
syle_host_test(memory_service "kernel;memory" sh krnl/tests/memory_service.sh)
syle_host_test(krnl_subsystems "architecture;kernel" sh krnl/tests/krnl_subsystems.sh)
syle_host_test(krnl_smp_concurrency "kernel;concurrency" sh krnl/tests/krnl_smp_concurrency.sh)
syle_host_test(tlb_shootdown "kernel;memory;cpu" sh krnl/tests/tlb_shootdown.sh)
syle_host_test(vtd_multi_domain "kernel;memory;device" sh krnl/tests/vtd_multi_domain.sh)
syle_host_test(second_disk "boot;device" sh boot/tests/second_disk.sh)
foreach(test IN ITEMS host_block host_console host_dma host_i8042 host_storage_devices
                      host_uart_input pci_pt xhci_buffers xhci_failure_log)
    syle_host_test(${test} "kernel;device" sh krnl/tests/${test}.sh)
endforeach()
syle_host_test(managed_host_context kernel sh krnl/tests/managed_host_context.sh)

foreach(test IN ITEMS guest_continuous firmware_lifecycle guest_resume_probe guest_shell_probe guest_terminal)
    syle_host_test(${test} management sh user/mgmt/tests/${test}.sh)
endforeach()
syle_host_test(linux_baseline guest sh guest/linux-baseline/test.sh)
set_tests_properties(host.linux_baseline PROPERTIES RESOURCE_LOCK syle_program_test)
