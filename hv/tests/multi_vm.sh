#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "${tmp:?}"' EXIT HUP INT TERM
build_multi_vm() {
    ${CXX:-g++} -std=c++20 -Wall -Wextra -Werror -O1 -g0 -fno-omit-frame-pointer \
    -fsanitize=address,undefined -fno-sanitize-recover=undefined -pthread \
    -ffunction-sections -fdata-sections -Wl,--gc-sections -Iinclude -Ihvpp \
    "$@" \
    hvpp/vmm.cpp hvpp/vmm/quota.cpp hvpp/vmm/admit.cpp hvpp/hv/hv.cpp hvpp/hv/domain.cpp hvpp/hv/slat.cpp \
    hvpp/vm/vm.cpp hvpp/vm/guest_control.cpp hvpp/vm/scheduler.cpp hvpp/vm/bus.cpp \
    hvpp/vm/vcpu/vcpu.cpp hvpp/vm/vmem/vmem.cpp hvpp/vm/irq/virq.cpp hvpp/vm/irq/vlapic.cpp \
    hvpp/vm/irq/vtimer.cpp hvpp/vm/vclock.cpp -o "$tmp/multi_vm"
}
export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0}
build_multi_vm hvpp/tests/multi_vm.cpp -DSYLE_NESTED_VMX
"$tmp/multi_vm" rollback
"$tmp/multi_vm"
test_pool() {
    build_multi_vm hvpp/tests/multi_vm_pool.cpp "$@"
    "$tmp/multi_vm" admission
    for slots in 1 2 3; do "$tmp/multi_vm" "$slots"; done
    "$tmp/multi_vm"
}
test_pool
test_pool -DSYLE_NESTED_VMX -DSYLE_NESTED_EXTENDED_PROFILE
