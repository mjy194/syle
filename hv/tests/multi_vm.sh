#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "${tmp:?}"' EXIT HUP INT TERM
${CXX:-g++} -std=c++20 -Wall -Wextra -Werror -O1 -g0 -fno-omit-frame-pointer \
    -fsanitize=address,undefined -fno-sanitize-recover=undefined -pthread \
    -ffunction-sections -fdata-sections -Wl,--gc-sections -Iinclude -Ihvpp \
    -DSYLE_MULTI_VM -DSYLE_NESTED_VMX -DSYLE_RUNTIME_SMP \
    hvpp/tests/multi_vm.cpp hvpp/vmm.cpp hvpp/hv/hv.cpp hvpp/hv/domain.cpp hvpp/hv/slat.cpp \
    hvpp/vm/vm.cpp hvpp/vm/guest_control.cpp hvpp/vm/scheduler.cpp hvpp/vm/bus.cpp \
    hvpp/vm/vcpu/vcpu.cpp hvpp/vm/vmem/vmem.cpp hvpp/vm/irq/virq.cpp hvpp/vm/irq/vlapic.cpp \
    hvpp/vm/irq/vtimer.cpp hvpp/vm/vclock.cpp -o "$tmp/multi_vm"
export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0}
"$tmp/multi_vm" rollback
"$tmp/multi_vm"
