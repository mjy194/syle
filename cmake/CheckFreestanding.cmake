foreach(required SYLE_IMAGE SYLE_NM SYLE_READELF)
    if(NOT DEFINED ${required} OR "${${required}}" STREQUAL "")
        message(FATAL_ERROR "Freestanding image check requires ${required}")
    endif()
endforeach()

execute_process(COMMAND "${SYLE_NM}" --undefined-only "${SYLE_IMAGE}"
    RESULT_VARIABLE nm_status OUTPUT_VARIABLE undefined ERROR_VARIABLE nm_error)
if(NOT nm_status EQUAL 0)
    message(FATAL_ERROR "Cannot inspect ${SYLE_IMAGE}: ${nm_error}")
endif()
string(STRIP "${undefined}" undefined)
if(NOT undefined STREQUAL "")
    message(FATAL_ERROR "Unresolved freestanding symbols in ${SYLE_IMAGE}:\n${undefined}")
endif()

execute_process(COMMAND "${SYLE_READELF}" --wide --section-headers "${SYLE_IMAGE}"
    RESULT_VARIABLE elf_status OUTPUT_VARIABLE sections ERROR_VARIABLE elf_error)
if(NOT elf_status EQUAL 0)
    message(FATAL_ERROR "Cannot inspect ${SYLE_IMAGE}: ${elf_error}")
endif()
if(sections MATCHES "\\.(preinit_array|init_array|fini_array|ctors|dtors)([. \t])")
    message(FATAL_ERROR
        "${SYLE_IMAGE} needs automatic initialization/termination, but its entry does not run it. Use constant-initialized raw storage and explicit object lifetimes.")
endif()

string(REPLACE "\r\n" "\n" _section_lines "${sections}")
string(REPLACE ";" "\\;" _section_lines "${_section_lines}")
string(REPLACE "\n" ";" _section_lines "${_section_lines}")
foreach(_line IN LISTS _section_lines)
    if(_line MATCHES "^[ \t]*\\[[ \t]*[0-9]+\\][ \t]+(\\.data(\\.[^ \t]*)?)[ \t]+[^ \t]+[ \t]+[0-9a-fA-F]+[ \t]+[0-9a-fA-F]+[ \t]+([0-9a-fA-F]+)")
        set(_sec_name "${CMAKE_MATCH_1}")
        set(_sec_size_hex "${CMAKE_MATCH_3}")
        if(NOT _sec_name MATCHES "^\\.data\\.rel\\.ro(\\.|$)" AND NOT _sec_size_hex MATCHES "^0+$")
            message(FATAL_ERROR
                "${SYLE_IMAGE} has non-zero ${_sec_name} section (0x${_sec_size_hex} bytes). Keep static pools zero-initialized in .bss.")
        endif()
    endif()
endforeach()
