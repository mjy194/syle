#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
sources="$here/../../hv/firmware_apic_guard.c $here/../../hvpp/vm/vcpu/guest_apic.cpp $here/../../hvpp/vm/vcpu/lapic.cpp $here/../../hvpp/vm/vcpu/lapic_timer.cpp"
python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined $sources "$here/firmware_apic_guard.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -ffreestanding -fno-builtin -c "$here/../../hv/firmware_apic_guard.c" -o "$tmp/guard.o"
