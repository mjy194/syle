#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
cat > "$build/headers.c" <<'EOF'
#include "hv/arch/x86/vmx/host.h"
#include "hv/arch/x86/vmx/host_state.h"
#include "hv/linux_vcpu_backend.h"
#if defined(SYLE_LINUX_VCPU_PREPARE_H) || defined(SYLE_LINUX_VCPU_HOST_H) || defined(SYLE_LINUX_GUEST_MEMORY_H) || defined(SYLE_SIMPLE_GUEST_H)
#error "VMX hardware headers must not import Guest loader interfaces"
#endif
#include "hv/firmware_vcpu_host.h"
#if defined(SYLE_LINUX_VCPU_PREPARE_H) || defined(SYLE_LINUX_VCPU_HOST_H) || defined(SYLE_LINUX_GUEST_MEMORY_H) || defined(SYLE_SIMPLE_GUEST_H)
#error "Firmware VMCS setup must not import Linux or prototype loaders"
#endif
#include "hv/linux_guest_memory.h"
#ifdef SYLE_SIMPLE_GUEST_H
#error "Linux Guest memory must not import the prototype Guest loader"
#endif
EOF
cat > "$build/hardware.cpp" <<'EOF'
#include "hvpp/hv/vmx/vmx_session.hpp"
#if defined(SYLE_LINUX_VCPU_PREPARE_H) || defined(SYLE_LINUX_GUEST_MEMORY_H) || defined(SYLE_FIRMWARE_MEMORY_H) || defined(SYLE_FIRMWARE_LAYOUT_H)
#error "VMX session must not import boot protocols or platform memory layouts"
#endif
EOF
# These conflicting Linux loader profiles must have no effect on hardware
# headers or implementation. The Linux loader itself still rejects them.
for profile in default windows runtime; do
    flags=''
    case "$profile" in
      windows) flags='-DSYLE_M2_WINDOWS';;
      runtime) flags='-DSYLE_M2_RUNTIME_SMP';;
    esac
    ${CC:-cc} -std=c11 -Wall -Wextra -Werror -I"$root" $flags \
        -DMG_NATIVE_GUEST_PF -DMG_DIAGNOSTIC_GUEST_PF -fsyntax-only \
        "$build/headers.c"
    ${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -I"$root" $flags \
        -DMG_NATIVE_GUEST_PF -DMG_DIAGNOSTIC_GUEST_PF -fsyntax-only \
        "$build/hardware.cpp" "$root/hvpp/hv/vmx/vmx_session.cpp"
done
printf '%s\n' 'VMX headers: no Linux/prototype loader imports or loader profile dependency PASS'
