#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CXX:-g++} -std=c++20 -Wall -Wextra -Werror -O1 -g0 -fno-omit-frame-pointer \
    -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -ffunction-sections -fdata-sections -Wl,--gc-sections -Iinclude -Ihvpp \
    hvpp/tests/session_sharing.cpp hvpp/hv/hv.cpp hvpp/hv/domain.cpp hvpp/hv/slat.cpp \
    hvpp/hv/vmx/ept.cpp hvpp/hv/vmx/vp.cpp hvpp/hv/vmx/vp_nested.cpp hvpp/hv/vmx/session.cpp \
    hvpp/hv/vmx/nested/nested_ept.cpp hvpp/hv/vmx/nested/nested_vmx.cpp \
    hvpp/vm/vm.cpp hvpp/vm/scheduler.cpp hvpp/vm/bus.cpp hvpp/vm/vcpu/vcpu.cpp hvpp/vm/vmem/vmem.cpp \
    hvpp/vm/irq/virq.cpp hvpp/vm/irq/vlapic.cpp hvpp/vm/irq/vtimer.cpp hvpp/vm/vclock.cpp \
    hvpp/vmm/memmgr.cpp -o "$tmp/session_sharing"
ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0} "$tmp/session_sharing"
