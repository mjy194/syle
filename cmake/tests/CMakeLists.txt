cmake_minimum_required(VERSION 3.20)
project(SyleFreestandingTest LANGUAGES C CXX ASM)

get_filename_component(SYLE_SOURCE_DIR "${CMAKE_CURRENT_LIST_DIR}/../.." ABSOLUTE)
include("${SYLE_SOURCE_DIR}/cmake/Freestanding.cmake")

function(probe_image target)
    add_executable(${target} entry.S probe.c ${ARGN})
    target_link_libraries(${target} PRIVATE syle_machine)
    target_link_options(${target} PRIVATE -nostdlib -static
        -T "${SYLE_SOURCE_DIR}/krnl/arch/x86_64/link.ld")
    set_target_properties(${target} PROPERTIES LINKER_LANGUAGE CXX
        LINK_DEPENDS "${SYLE_SOURCE_DIR}/krnl/arch/x86_64/link.ld")
    syle_check_freestanding(${target})
endfunction()

probe_image(cxx_probe probe.cpp)
probe_image(dynamic_init probe.cpp dynamic_init.cpp)
set_target_properties(dynamic_init PROPERTIES EXCLUDE_FROM_ALL TRUE)
