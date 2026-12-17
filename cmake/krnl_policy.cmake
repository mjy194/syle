# Firmware-owned policy, off by default. These definitions are private to the
# kernel; merely presenting a virtual controller or IOMMU grants no access.
set(SYLE_BLOCK_DEVICE "none" CACHE STRING "Early storage: none, ata, xhci")
set_property(CACHE SYLE_BLOCK_DEVICE PROPERTY STRINGS none ata xhci)
set(SYLE_BLOCK_VIEW "none" CACHE STRING "Early storage view: none, whole, gpt")
set_property(CACHE SYLE_BLOCK_VIEW PROPERTY STRINGS none whole gpt)
option(SYLE_BLOCK_PERSIST "Explicitly allow writes to the selected backing view" OFF)
set(SYLE_BLOCK_BDF "0x10000" CACHE STRING "Selected segment-0 PCI BDF, encoded bus:8/device:5/function:3")
set(SYLE_BLOCK_ROOT_PORT "0" CACHE STRING "Selected one-based USB BOT root port (xHCI only)")
set(SYLE_BLOCK_SECTORS "0" CACHE STRING "Expected 512-byte disk sectors")
set(SYLE_BLOCK_FIRST "0" CACHE STRING "Exact first LBA of the selected GPT partition")
set(SYLE_BLOCK_COUNT "0" CACHE STRING "Exact sector count of the selected GPT partition")
set(SYLE_BLOCK_GPT_LO "0" CACHE STRING "Expected GPT disk GUID low on-disk LE word")
set(SYLE_BLOCK_GPT_HI "0" CACHE STRING "Expected GPT disk GUID high on-disk LE word")
set(SYLE_IOMMU_BDF "0x10000" CACHE STRING "Explicit segment-0 VT-d assignment BDF; 0x10000 disables")

function(syle_policy_number name max)
    set(value "${${name}}")
    if(NOT value MATCHES "^(0|[1-9][0-9]*|0x[0-9a-fA-F]+)$")
        message(FATAL_ERROR "${name}: expected a nonnegative decimal or hex integer")
    endif()
    if(max STREQUAL "u64")
        if(value MATCHES "^0x")
            string(LENGTH "${value}" length)
            if(length GREATER 18)
                message(FATAL_ERROR "${name}: expected a 64-bit hex word")
            endif()
        elseif(NOT value STREQUAL "0")
            message(FATAL_ERROR "${name}: use a 64-bit 0x-prefixed hex word")
        endif()
    else()
        string(LENGTH "${value}" length)
        if(length GREATER 10 OR value GREATER max)
            message(FATAL_ERROR "${name}: positive integer exceeds supported range")
        endif()
    endif()
endfunction()

syle_policy_number(SYLE_BLOCK_BDF 65536)
syle_policy_number(SYLE_BLOCK_ROOT_PORT 255)
syle_policy_number(SYLE_BLOCK_SECTORS 4294967295)
syle_policy_number(SYLE_BLOCK_FIRST 4294967295)
syle_policy_number(SYLE_BLOCK_COUNT 4294967295)
syle_policy_number(SYLE_BLOCK_GPT_LO u64)
syle_policy_number(SYLE_BLOCK_GPT_HI u64)
syle_policy_number(SYLE_IOMMU_BDF 65536)

if(SYLE_BLOCK_DEVICE STREQUAL "none")
    set(block_transport 0)
    if(SYLE_BLOCK_PERSIST OR NOT SYLE_BLOCK_VIEW STREQUAL "none")
        message(FATAL_ERROR "Select a block device before enabling a view or persistence")
    endif()
elseif(SYLE_BLOCK_DEVICE STREQUAL "ata")
    set(block_transport 1)
    if(NOT SYLE_BLOCK_BDF EQUAL 40 OR NOT SYLE_BLOCK_ROOT_PORT EQUAL 0 OR
       NOT SYLE_BLOCK_VIEW STREQUAL "whole" OR SYLE_BLOCK_SECTORS EQUAL 0 OR
       SYLE_BLOCK_SECTORS GREATER 268435455 OR NOT SYLE_BLOCK_GPT_LO EQUAL 0 OR
       NOT SYLE_BLOCK_GPT_HI EQUAL 0)
        message(FATAL_ERROR "ATA requires 00:05.0, expected LBA28 capacity and a whole-disk view")
    endif()
elseif(SYLE_BLOCK_DEVICE STREQUAL "xhci")
    set(block_transport 2)
    if(SYLE_BLOCK_BDF GREATER 65535 OR SYLE_BLOCK_ROOT_PORT EQUAL 0 OR SYLE_BLOCK_SECTORS EQUAL 0)
        message(FATAL_ERROR "xHCI requires explicit BDF, root port and expected capacity")
    endif()
    if((SYLE_BLOCK_PERSIST OR SYLE_BLOCK_VIEW STREQUAL "gpt") AND
       SYLE_BLOCK_GPT_LO EQUAL 0 AND SYLE_BLOCK_GPT_HI EQUAL 0)
        message(FATAL_ERROR "Writable xHCI and GPT views require the expected disk GUID")
    endif()
else()
    message(FATAL_ERROR "Unsupported SYLE_BLOCK_DEVICE")
endif()

if(SYLE_BLOCK_VIEW STREQUAL "none" AND block_transport EQUAL 0)
    set(block_view 0)
elseif(SYLE_BLOCK_VIEW STREQUAL "whole")
    set(block_view 1)
    if(NOT SYLE_BLOCK_FIRST EQUAL 0 OR NOT SYLE_BLOCK_COUNT EQUAL 0)
        message(FATAL_ERROR "A whole-disk view cannot specify a partition span")
    endif()
elseif(SYLE_BLOCK_VIEW STREQUAL "gpt" AND block_transport EQUAL 2)
    set(block_view 2)
    math(EXPR block_end "${SYLE_BLOCK_FIRST} + ${SYLE_BLOCK_COUNT}")
    if(SYLE_BLOCK_FIRST EQUAL 0 OR SYLE_BLOCK_COUNT EQUAL 0 OR block_end GREATER SYLE_BLOCK_SECTORS)
        message(FATAL_ERROR "A GPT view requires a nonempty in-range partition span")
    endif()
else()
    message(FATAL_ERROR "Select a supported SYLE_BLOCK_VIEW explicitly")
endif()

if(NOT SYLE_IOMMU_BDF EQUAL 65536)
    math(EXPR iommu_function "${SYLE_IOMMU_BDF} & 7")
    if(SYLE_IOMMU_BDF GREATER 255 OR NOT iommu_function EQUAL 0)
        message(FATAL_ERROR "The existing device dispatcher only supports segment 0, bus 0/function 0")
    endif()
    if(NOT block_transport EQUAL 0 AND SYLE_IOMMU_BDF EQUAL SYLE_BLOCK_BDF)
        message(FATAL_ERROR "A host-storage controller cannot be assigned to the Guest")
    endif()
endif()

target_compile_definitions(syle_kernel PRIVATE
    SYLE_PLATFORM_BLOCK_TRANSPORT=${block_transport}u
    SYLE_PLATFORM_BLOCK_VIEW=${block_view}u
    SYLE_PLATFORM_BLOCK_PERSIST=$<BOOL:${SYLE_BLOCK_PERSIST}>
    SYLE_PLATFORM_BLOCK_BDF=${SYLE_BLOCK_BDF}u
    SYLE_PLATFORM_BLOCK_PORT=${SYLE_BLOCK_ROOT_PORT}u
    SYLE_PLATFORM_BLOCK_SECTORS=${SYLE_BLOCK_SECTORS}ULL
    SYLE_PLATFORM_BLOCK_FIRST=${SYLE_BLOCK_FIRST}ULL
    SYLE_PLATFORM_BLOCK_COUNT=${SYLE_BLOCK_COUNT}ULL
    SYLE_PLATFORM_BLOCK_GPT_LO=${SYLE_BLOCK_GPT_LO}ULL
    SYLE_PLATFORM_BLOCK_GPT_HI=${SYLE_BLOCK_GPT_HI}ULL
    SYLE_PLATFORM_IOMMU_BDF=${SYLE_IOMMU_BDF}u)
