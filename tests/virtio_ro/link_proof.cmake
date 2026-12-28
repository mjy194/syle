# Isolated static proof. The driver prepares a fresh, localized PMM object.
get_target_property(proof_base syle_test_base SOURCES)
if(NOT "${kernel}/mem/memory.cpp" IN_LIST proof_base)
    message(FATAL_ERROR "Cannot identify the diagnostic PMM for replacement")
endif()
list(REMOVE_ITEM proof_base "${kernel}/mem/memory.cpp")
add_executable(virtio_authority_proof EXCLUDE_FROM_ALL
    $<TARGET_OBJECTS:efi_test_core> $<TARGET_OBJECTS:efi_test_probe>
    ${proof_base} "${CMAKE_BINARY_DIR}/k-authority.o" "${CMAKE_CURRENT_LIST_DIR}/wb_publish.c"
    ${kernel}/boot/main.cpp ${kernel}/user/ring3.cpp ${kernel}/user/ring3_entry.S ${kernel}/boot/user_elf.c)
target_link_libraries(virtio_authority_proof PRIVATE syle_test_flags)
target_compile_definitions(virtio_authority_proof PRIVATE SYLE_HOST_CPU_COUNT=4)
target_compile_options(virtio_authority_proof PRIVATE "$<$<COMPILE_LANGUAGE:C>:-fno-builtin>")
target_link_options(virtio_authority_proof PRIVATE -nostdlib -static -T "${kernel}/arch/x86_64/link.ld" -Map=kernel.map)
set_target_properties(virtio_authority_proof PROPERTIES OUTPUT_NAME authority-link-proof.elf
    LINKER_LANGUAGE CXX LINK_DEPENDS "${kernel}/arch/x86_64/link.ld")
syle_check_freestanding(virtio_authority_proof)
