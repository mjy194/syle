#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
${CXX:-c++} -std=c++20 -DSYLE_HOST_SMP -Wall -Wextra -Werror -no-pie -mgeneral-regs-only \
    -fsanitize=address,undefined -fno-sanitize-recover=all tests/cpu_ap.cpp cpu/cpu.cpp cpu/ap.cpp cpu/smp_cpu.cpp \
    cpu/smp_entry.S -o "$tmp/test"
for mode in ok seal_failure; do "$tmp/test" "$mode"; done
