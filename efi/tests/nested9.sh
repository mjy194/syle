#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
./tests/nested1-policy.sh
cc -g -Wall -Wextra -Werror -fsanitize=address,undefined ../krnl/tests/nested_events.c ../hv/nested_events.c -o build/nested-pf-route-test
ASAN_OPTIONS=detect_leaks=0 build/nested-pf-route-test
cc -g -Wall -Wextra -Werror -fsanitize=address,undefined ../krnl/tests/nested_entry.c ../hv/nested_events.c ../hvpp/hv/vmx/nested/nested_vmx.c -o build/nested-entry-test
ASAN_OPTIONS=detect_leaks=0 build/nested-entry-test
make -f ../experiments/efi-make/Makefile vmx-nested-pf-route
set +e
ESP_DIR=build/vmx-nested-pf-route-esp timeout 90 scripts/run.sh smoke >build/nested9-tcg.log 2>&1
status=$?
set -e
[[ $status == 33 ]]
grep -q 'VMX.UNAVAILABLE CPUID.VMX=0' build/nested9-tcg.log
! grep -q 'NESTED.N9_PASS\|VMX.ROOT_ENTERED\|PANIC' build/nested9-tcg.log
echo 'PASS N9 pure policies/build/TCG skip; real nesting not tested'
