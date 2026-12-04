#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
./tests/nested1-policy.sh
cc -g -Wall -Wextra -Werror -fsanitize=address,undefined ../krnl/tests/nested_ept.c ../hvpp/hv/vmx/nested/nested_ept.c -o build/nested-ept-test
ASAN_OPTIONS=detect_leaks=0 build/nested-ept-test
cc -g -Wall -Wextra -Werror -fsanitize=address,undefined ../krnl/tests/nested_ept_sparse.c ../hvpp/hv/vmx/nested/nested_ept_sparse.c -o build/nested-ept-sparse-test
ASAN_OPTIONS=detect_leaks=0 build/nested-ept-sparse-test
cc -g -Wall -Wextra -Werror -fsanitize=address,undefined ../krnl/tests/nested_ept_large.c ../hvpp/hv/vmx/nested/nested_ept.c -o build/nested-ept-large-test
ASAN_OPTIONS=detect_leaks=0 build/nested-ept-large-test
cc -g -Wall -Wextra -Werror -fsanitize=address,undefined ../krnl/tests/nested_ept_sparse_ad.c ../hvpp/hv/vmx/nested/nested_ept_sparse.c -o build/nested-ept-sparse-ad-test
ASAN_OPTIONS=detect_leaks=0 build/nested-ept-sparse-ad-test
cc -g -Wall -Wextra -Werror -fsanitize=address,undefined ../krnl/tests/nested_ept_ad.c ../hvpp/hv/vmx/nested/nested_ept_ad.c ../hvpp/hv/vmx/nested/nested_ept.c -o build/nested-ept-ad-test
ASAN_OPTIONS=detect_leaks=0 build/nested-ept-ad-test
cc -g -Wall -Wextra -Werror -fsanitize=address,undefined ../krnl/tests/nested_ept_ad_prefix.c ../hvpp/hv/vmx/nested/nested_ept_ad.c ../hvpp/hv/vmx/nested/nested_ept.c -o build/nested-ept-ad-prefix-test
ASAN_OPTIONS=detect_leaks=0 build/nested-ept-ad-prefix-test
make -f ../experiments/efi-make/Makefile vmx-nested-ept-ad-fail
set +e
ESP_DIR=build/vmx-nested-ept-ad-fail-esp timeout 90 scripts/run.sh smoke >build/nested16-tcg.log 2>&1
status=$?
set -e
[[ $status == 33 ]]
grep -q 'VMX.UNAVAILABLE CPUID.VMX=0' build/nested16-tcg.log
! grep -q 'NESTED.N16A_PASS\|VMX.ROOT_ENTERED\|PANIC' build/nested16-tcg.log
echo 'PASS N16A pure policies/build/TCG skip; nested EPT hardware not tested'
