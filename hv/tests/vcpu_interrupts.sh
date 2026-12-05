#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
  "$root/hvpp/tests/vcpu_interrupts.cpp" "$root/hvpp/vm/vcpu/vcpu_interrupts.cpp" \
  "$root/hvpp/vm/vcpu/state.cpp" "$root/hvpp/hv/hvcpu.cpp" \
  "$root/hvpp/vm/vcpu/guest_apic.cpp" "$root/hvpp/vm/vcpu/lapic.cpp" "$root/hvpp/vm/vcpu/lapic_timer.cpp" \
  -o "$tmp/test"
ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0} "$tmp/test"
echo "vCPU LAPIC: borrowed ownership, dispatch, masking, level EOI, MMIO/MSR and timer PASS"
