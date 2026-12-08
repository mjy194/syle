#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
sources="$here/../../hvpp/vm/irq/firmware_apic_guard.cpp $here/../../hvpp/vm/vcpu/lapic.cpp"
python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined $sources "$here/firmware_apic_guard.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -ffreestanding -fno-builtin -c "$here/../../hvpp/vm/irq/firmware_apic_guard.cpp" -o "$tmp/guard.o"
