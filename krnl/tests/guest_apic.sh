#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
  "$root/hvpp/vm/vcpu/guest_apic.cpp" "$root/hvpp/vm/vcpu/lapic.cpp" "$root/hvpp/vm/vcpu/lapic_timer.cpp" \
  "$root/krnl/tests/guest_apic.c" -o "$build/test"
"$build/test"
${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -ffreestanding -mno-red-zone \
  -c "$root/hvpp/vm/vcpu/guest_apic.cpp" -o "$build/model.o"
