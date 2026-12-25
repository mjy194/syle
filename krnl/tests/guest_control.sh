#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 ../tools/host_cc.py -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -fno-omit-frame-pointer \
    ../hvpp/vm/guest_control.cpp ../hvpp/hv/hv.cpp ../hvpp/hv/domain.cpp ../hvpp/hv/slat.cpp ../hvpp/vm/vmem/vmem.cpp \
    ../hvpp/vm/vcpu/vcpu.cpp ../hvpp/vm/irq/vtimer.cpp ../hvpp/vm/irq/vlapic.cpp ../hvpp/vm/irq/virq.cpp \
    ../hvpp/vm/bus.cpp ../hvpp/vm/vm.cpp ../hvpp/vm/scheduler.cpp ../hvpp/vm/vclock.cpp \
    ../hvpp/vmm.cpp tests/guest_control.c -o "$build/test"
ASAN_OPTIONS=detect_leaks=0 "$build/test"
