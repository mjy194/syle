#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
profile=
if [ "${1:-}" = vmx-native-turns ]; then
  profile="-DSYLE_NESTED_VMX -DSYLE_NESTED_VMX_TIMER"
fi
${CXX:-g++} $profile -std=c++20 -Wall -Wextra -Werror -O1 -g0 -fno-omit-frame-pointer \
  -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -ffunction-sections -fdata-sections -Wl,--gc-sections -Iinclude -Ihv -Ihvpp \
  hvpp/tests/hvm_scalar_io.cpp hvpp/hv/hv.cpp hvpp/hv/domain.cpp hvpp/hv/slat.cpp hvpp/hv/vmx/ept.cpp hvpp/hv/vmx/vp.cpp hvpp/hv/vmx/vp_nested.cpp hvpp/hv/vmx/session.cpp \
  hvpp/hv/vmx/nested/nested_ept.cpp \
  hvpp/hv/vmx/nested/nested_vmx.cpp \
  hvpp/vmm.cpp hvpp/vmm_memory.cpp hvpp/vmm/memmgr.cpp hvpp/vmm/devmgr.cpp hvpp/vm/guest_control.cpp hvpp/vm/scheduler.cpp \
  hvpp/vm/vm.cpp hvpp/vm/bus.cpp hvpp/vm/vcpu/vcpu.cpp hvpp/vm/vmem/vmem.cpp \
  hvpp/vm/irq/virq.cpp hvpp/vm/irq/vlapic.cpp hvpp/vm/irq/vtimer.cpp hvpp/vm/vclock.cpp \
  -o "$tmp/hvm_scalar_io"
ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0} "$tmp/hvm_scalar_io" "$@"
