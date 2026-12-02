# HV owns its source set; callers provide the freestanding machine ABI.
add_library(syle_hv OBJECT)
target_sources(syle_hv PRIVATE
    ${hv}/core/hv.cpp
    ${hv}/core/vm.cpp
    ${hv}/core/vmm.cpp
    ${hv}/devices/hpet.c)
target_link_libraries(syle_hv PRIVATE syle_machine)
if(NOT SYLE_M2)
    target_sources(syle_hv PRIVATE
        ${hv}/guest_control.c
        ${hv}/core/instance.c
        ${hv}/vmx_memory.c
        ${hv}/vmx.c
        ${hv}/vmx_policy.c)
endif()
