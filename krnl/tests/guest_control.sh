#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 ../tools/host_cc.py -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -fno-omit-frame-pointer \
    ../hvpp/vm/guest_control.cpp ../hv/core/instance.c ../hvpp/hv/hv.cpp ../hvpp/vm/vm.cpp ../hvpp/vm/scheduler.cpp ../hvpp/vm/vclock.cpp \
    ../hvpp/vmm.cpp ../hvpp/compat/legacy_bridge.cpp tests/guest_control.c -o "$build/test"
ASAN_OPTIONS=detect_leaks=0 "$build/test"
