# HV owns its source set; callers provide the freestanding machine ABI.
add_library(syle_hv OBJECT)
target_sources(syle_hv PRIVATE ${hvpp}/vm/devices/hpet.cpp)
add_subdirectory("${hvpp}" "${CMAKE_CURRENT_BINARY_DIR}/hvpp")
target_link_libraries(syle_hv PRIVATE syle_machine)
target_compile_options(syle_hv PRIVATE
    "$<$<COMPILE_LANGUAGE:CXX>:-fno-threadsafe-statics;-fno-use-cxa-atexit>")
if(NOT SYLE_UEFI_RUNTIME AND NOT SYLE_M2)
    target_sources(syle_hv PRIVATE
        ${hvpp}/vm/guest_control.c
        ${hv}/core/instance.c
        ${hv}/vmx_memory.c
        ${hv}/vmx.c
        ${hv}/vmx_policy.c)
endif()
