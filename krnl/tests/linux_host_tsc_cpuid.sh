#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
b=$(mktemp -d);trap 'rm -rf "$b"' EXIT HUP INT TERM
python3 ../tools/host_cc.py -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined ../hv/linux_host_tsc_cpuid.c ../hvpp/vm/vcpu/policy.cpp tests/linux_host_tsc_cpuid.c -o "$b/test"
ASAN_OPTIONS=detect_leaks=0 "$b/test"

EXTRA_CLOCK_DEFS=-DMG_HOST_CLOCK_TSC_FREQ EXTRA_CLOCK_SOURCES=hv/linux_host_tsc_cpuid.c sh tests/linux_host_clock_dispatch.sh
