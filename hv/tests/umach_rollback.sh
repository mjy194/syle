#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "${tmp:?}"' EXIT HUP INT TERM
${CXX:-g++} -std=c++20 -O1 -Wall -Wextra -Werror -fno-rtti -fno-exceptions -no-pie \
    -fsanitize=address,undefined -fno-sanitize-recover=all -Iinclude -Ihvpp \
    hvpp/tests/umach_rollback.cpp \
    hvpp/vmm.cpp hvpp/vmm/quota.cpp hvpp/vmm/admit.cpp \
    hvpp/hv/hv.cpp hvpp/hv/domain.cpp hvpp/hv/slat.cpp \
    hvpp/vm/vm.cpp hvpp/vm/scheduler.cpp hvpp/vm/bus.cpp \
    hvpp/vm/vcpu/vcpu.cpp hvpp/vm/vmem/vmem.cpp \
    hvpp/vm/irq/virq.cpp hvpp/vm/irq/vlapic.cpp hvpp/vm/irq/vtimer.cpp \
    hvpp/vm/vclock.cpp \
    -o "$tmp/umach_rollback"
ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0} "$tmp/umach_rollback"
echo 'vmm_mgr_rollback: empty rollback, quarantined STOP retry, retained failures and out-of-order reuse PASS'
