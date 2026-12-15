#!/bin/sh
# Host-only component; not wired into runtime.
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 tools/host_cc.py -std=c11 -Ikrnl -Ihv -Ihvpp -Wall -Wextra -Werror -fsanitize=address,undefined -g krnl/host-tests/guest_wait.c hvpp/vm/guest_wait.cpp -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -Ikrnl -Ihv -Ihvpp -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only -mno-red-zone -c hvpp/vm/guest_wait.cpp -o "$tmp/model.o"
