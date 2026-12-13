#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
 "$root/hvpp/hv/hv.cpp" "$root/hvpp/hv/hvmem.cpp" "$root/hvpp/vm/vm.cpp" "$root/hvpp/vm/vclock.cpp" "$root/hvpp/vm/scheduler.cpp" "$root/hvpp/vm/exit_dispatch.cpp" "$root/hvpp/vmm.cpp" \
 "$root/hvpp/vmm_cpu.cpp" "$root/hvpp/hv/hvcpu.cpp" \
 "$root/hvpp/vm/vcpu/state.cpp" "$root/hvpp/vm/vcpu/exc_unit.cpp" "$root/hvpp/vm/vcpu/idle_pol.cpp" "$root/hvpp/tests/vcpu_binding.cpp" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
