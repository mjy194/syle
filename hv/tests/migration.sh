#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cd "$root"
${CXX:-g++} -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=undefined \
    -ffunction-sections -fdata-sections -Wl,--gc-sections -Iinclude -Ihv -Ihvpp \
    hvpp/tests/migration.cpp hvpp/hv/hv.cpp hvpp/hv/domain.cpp hvpp/hv/slat.cpp \
    hvpp/hv/vmx/ept.cpp hvpp/hv/vmx/nested/nested_ept.cpp hvpp/hv/vmx/nested/nested_vmx.cpp \
    hvpp/hv/vmx/vp.cpp hvpp/hv/vmx/vp_nested.cpp hvpp/hv/vmx/session.cpp hvpp/hv/vmx/vmx_entry.S \
    hvpp/vm/vm.cpp hvpp/vm/scheduler.cpp hvpp/vm/vcpu/vcpu.cpp hvpp/vm/vmem/vmem.cpp hvpp/vm/vmem/guest_access.cpp \
    hvpp/vm/irq/virq.cpp hvpp/vm/irq/vlapic.cpp hvpp/vm/irq/vtimer.cpp hvpp/vm/vclock.cpp hvpp/vm/bus.cpp \
    -o "$tmp/migration"
ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0} "$tmp/migration"
