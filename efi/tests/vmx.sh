#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
c++ -std=c++20 -I../include -g -Wall -Wextra -Werror -fsanitize=address,undefined -DSYLE_MTRR_POLICY_ONLY -DSYLE_VMX_PROBE_POLICY_ONLY \
    ../hvpp/hv/vmx/vmx_probe.cpp ../hvpp/hv/vmx/mtrr_memory.cpp ../hvpp/tests/vmx_mtrr_probe.cpp -o build/vmx-policy-test
ASAN_OPTIONS=detect_leaks=0 build/vmx-policy-test
make -f ../experiments/efi-make/Makefile vmx
set +e
ESP_DIR=build/vmx-esp timeout 90 scripts/run.sh smoke > build/vmx-tcg.log 2>&1
status=$?
set -e
[[ $status == 33 ]]
grep -q 'VMX.UNAVAILABLE CPUID.VMX=0' build/vmx-tcg.log
grep -q 'STAGE0.SMOKE_PASS' build/vmx-tcg.log
! grep -q 'VMX.ROOT_ENTERED\|VMX.ROOT_ROUNDTRIP_PASS\|PANIC' build/vmx-tcg.log
echo 'PASS: policy cases and TCG unavailable path only; VMX instructions NOT tested'
