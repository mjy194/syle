#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CXX:-g++} -std=c++20 -Wall -Wextra -Werror -O1 -g0 -fno-omit-frame-pointer \
  -fsanitize=address,undefined -fno-sanitize-recover=undefined \
  -ffunction-sections -fdata-sections -Wl,--gc-sections -Iinclude -Ihv -Ihvpp \
  hvpp/tests/hvm_scalar_io.cpp hvpp/hv/hv.cpp hvpp/hv/hvmem.cpp hvpp/hv/vmx/ept.cpp hvpp/hv/vmx/vmx_backend.cpp hvpp/hv/vmx/vmx_session.cpp \
  hvpp/hv/vmx/nested/nested_ept.cpp hvpp/hv/vmx/nested/nested_ept_ad.cpp hvpp/hv/vmx/nested/nested_ept_sparse.cpp \
  hvpp/vmm.cpp hvpp/vmm_memory.cpp hvpp/vmm/memmgr.cpp hvpp/vmm/devmgr.cpp hvpp/vm/guest_control.cpp hvpp/vm/scheduler.cpp \
  hvpp/vm/vm.cpp hvpp/vm/bus.cpp hvpp/vm/vcpu/vcpu.cpp hvpp/vm/vmem/vmem.cpp \
  hvpp/vm/irq/virq.cpp hvpp/vm/irq/vlapic.cpp hvpp/vm/irq/vtimer.cpp hvpp/vm/vclock.cpp \
  -o "$tmp/hvm_scalar_io"
ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0} "$tmp/hvm_scalar_io" "$@"
