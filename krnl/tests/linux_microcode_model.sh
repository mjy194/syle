#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d /tmp/syle-lmc-test.XXXXXX)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g krnl/host-tests/linux_microcode_model.c hvpp/vm/vcpu/microcode_model.cpp hvpp/vm/vcpu/cpu_commit.cpp hvpp/vm/vcpu/policy.cpp -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only -mno-red-zone -c hvpp/vm/vcpu/microcode_model.cpp -o "$tmp/model.o"
