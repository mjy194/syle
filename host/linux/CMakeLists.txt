add_executable(syle-hostctl ctl.c)
target_compile_options(syle-hostctl PRIVATE -Wall -Wextra -Werror -O2)

# The kernel owns the module ABI and incremental dependency checks. Stage
# inputs in the binary tree so Kbuild never writes to the source checkout.
set(KDIR "/lib/modules/${CMAKE_SYSTEM_VERSION}/build" CACHE PATH "Linux kernel build tree")
foreach(file IN ITEMS Kbuild main.c session.c uapi.h ../common/vmx_session.c
                      ../common/vmx_session.h ../common/uapi_common.h
                      ../../include/syle/vmx_gate.h ../../include/syle/pci_inventory.h)
    configure_file("${file}" "${CMAKE_CURRENT_BINARY_DIR}/${file}" COPYONLY)
endforeach()
add_custom_target(linux_module
    COMMAND make -C "${KDIR}" "M=${CMAKE_CURRENT_BINARY_DIR}" modules
    BYPRODUCTS "${CMAKE_CURRENT_BINARY_DIR}/syle_host.ko"
    VERBATIM)
add_custom_target(linux_host DEPENDS linux_module syle-hostctl)
