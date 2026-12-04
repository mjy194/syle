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
cc -g -Wall -Wextra -Werror -fsanitize=address,undefined ../krnl/tests/nested_ept_contexts.c ../hv/nested_ept_contexts.c ../hvpp/hv/vmx/nested/nested_ept_sparse.c -o build/nested-ept-contexts-test
ASAN_OPTIONS=detect_leaks=0 build/nested-ept-contexts-test
cc -g -Wall -Wextra -Werror -fsanitize=address,undefined ../krnl/tests/nested_ept_ad0.c ../hvpp/hv/vmx/nested/nested_ept.c -o build/nested-ept-ad0-test
ASAN_OPTIONS=detect_leaks=0 build/nested-ept-ad0-test
cc -g -Wall -Wextra -Werror -fsanitize=address,undefined ../krnl/tests/nested_memory_type.c ../hv/nested_memory_type.c -o build/nested-memory-type-test
ASAN_OPTIONS=detect_leaks=0 build/nested-memory-type-test
make -f ../experiments/efi-make/Makefile vmx-nested-memory
set +e
ESP_DIR=build/vmx-nested-memory-esp timeout 90 scripts/run.sh smoke >build/nested17-tcg.log 2>&1
status=$?
set -e
[[ $status == 33 ]]
grep -q 'VMX.UNAVAILABLE CPUID.VMX=0' build/nested17-tcg.log
! grep -q 'NESTED.N17_PASS\|VMX.ROOT_ENTERED\|PANIC' build/nested17-tcg.log
echo 'PASS N17 pure policies/build/TCG skip; nested EPT hardware not tested'
