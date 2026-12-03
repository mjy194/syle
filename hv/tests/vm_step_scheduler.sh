#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    "$root/hvpp/hv/hv.cpp" \
    "$root/hvpp/vm/vm.cpp" \
    "$root/hvpp/vm/vclock.cpp" \
    "$root/hvpp/vm/scheduler.cpp" "$root/hvpp/vm/exit_dispatch.cpp" \
    "$root/hvpp/vm/devices/vdev.cpp" \
    "$root/hvpp/vm/devices/hpet.cpp" \
    "$root/hvpp/vm/devices/pit/channel2.c" \
    "$root/hvpp/vm/devices/uart/model.c" \
    "$root/hvpp/vm/devices/pic/masked.c" \
    "$root/hvpp/vm/devices/legacy_isa.c" \
    "$root/hvpp/vm/devices/pit/channel0.c" \
    "$root/hvpp/vm/devices/pic/master.c" \
    "$root/hvpp/vm/devices/uart/runtime.c" \
    "$root/hvpp/tests/vm_step_scheduler.cpp" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
