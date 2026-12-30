# Pure C++20 HV + VMM core target.
add_library(syle_hv OBJECT)
add_subdirectory("${hvpp}" "${CMAKE_CURRENT_BINARY_DIR}/hvpp")
target_link_libraries(syle_hv PRIVATE syle_hv_machine)
