#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
python3 ../tools/host_cc.py -std=c11 -g -Wall -Wextra -Werror -fsanitize=address,undefined ../krnl/tests/lapic.c ../hvpp/vm/vcpu/lapic.cpp -o build/lapic-policy-test
ASAN_OPTIONS=detect_leaks=0 build/lapic-policy-test
make -f ../experiments/efi-make/Makefile vmx-collision-deliver
set +e
ESP_DIR=build/vmx-collision-deliver-esp timeout 90 scripts/run.sh smoke > build/collision-deliver-tcg.log 2>&1
status=$?
set -e
[[ $status == 33 ]]
grep -q 'VMX.UNAVAILABLE CPUID.VMX=0' build/collision-deliver-tcg.log
! grep -q 'APIC.COLLISION_DELIVERY_PASS\|VMX.ROOT_ENTERED\|PANIC' build/collision-deliver-tcg.log
echo 'PASS exit policy/compile/TCG skip; active interrupt-window hardware execution not tested'
