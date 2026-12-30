include_guard(GLOBAL)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Each image supplies its entry and linker script. Using ld for both languages
# keeps C++ compilation from implicitly adding libstdc++, libgcc or CRT startup.
# Unsupported compiler/runtime references must fail the final link.
set(CMAKE_LINK_DEPENDS_USE_LINKER FALSE)
set(CMAKE_C_LINK_EXECUTABLE "<CMAKE_LINKER> <LINK_FLAGS> <OBJECTS> -o <TARGET> <LINK_LIBRARIES>")
set(CMAKE_CXX_LINK_EXECUTABLE "<CMAKE_LINKER> <LINK_FLAGS> <OBJECTS> -o <TARGET> <LINK_LIBRARIES>")

add_library(freestanding_cxx INTERFACE)
target_compile_features(freestanding_cxx INTERFACE cxx_std_20)
target_compile_options(freestanding_cxx INTERFACE
    "$<$<COMPILE_LANGUAGE:CXX>:-fno-exceptions;-fno-rtti;-fno-threadsafe-statics;-fno-use-cxa-atexit>")

add_library(freestanding INTERFACE)
target_link_libraries(freestanding INTERFACE freestanding_cxx)
target_compile_options(freestanding INTERFACE
    "$<$<COMPILE_LANGUAGE:C,CXX>:-ffreestanding;-fshort-wchar;-mno-red-zone;-mgeneral-regs-only;-fno-stack-protector;-fno-stack-check;-fno-asynchronous-unwind-tables;-fno-unwind-tables;-Wall;-Wextra;-Werror;-g;-O1>")

add_library(syle_kernel_flags INTERFACE)
target_link_libraries(syle_kernel_flags INTERFACE freestanding)
target_compile_options(syle_kernel_flags INTERFACE
    "$<$<COMPILE_LANGUAGE:C,CXX>:-fno-pic;-fno-pie;-mcmodel=small>"
    "$<$<COMPILE_LANGUAGE:ASM>:-g;-fno-pie>")
target_compile_definitions(syle_kernel_flags INTERFACE
    "$<$<COMPILE_LANGUAGE:C,CXX>:SYLE_KERNEL>")
target_include_directories(syle_kernel_flags INTERFACE "${SYLE_SOURCE_DIR}/include")

# Pure guest-OS-agnostic HV core interface flags (consumed by syle_hv).
add_library(syle_hv_machine INTERFACE)
target_link_libraries(syle_hv_machine INTERFACE syle_kernel_flags)

# Keep production feature definitions out of diagnostic kernels.
add_library(syle_machine INTERFACE)
target_link_libraries(syle_machine INTERFACE syle_hv_machine)

function(syle_check_freestanding target)
    # Neither kernel_entry nor the management entry walks constructor arrays.
    # constinit raw pools + explicit construction are supported; accepting a
    # successfully linked but never initialized C++ global is not.
    add_custom_command(TARGET ${target} POST_BUILD
        COMMAND "${CMAKE_COMMAND}"
            "-DSYLE_IMAGE=$<TARGET_FILE:${target}>"
            "-DSYLE_NM=${CMAKE_NM}"
            "-DSYLE_READELF=${CMAKE_READELF}"
            -P "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/CheckFreestanding.cmake"
        VERBATIM)
    set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS
        "${CMAKE_CURRENT_FUNCTION_LIST_DIR}/CheckFreestanding.cmake")
endfunction()
