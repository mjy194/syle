#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
tests/nested36a.sh
tests/nested38ca.sh
python3 tests/nested_owner_completion.py
out=$(mktemp -d /tmp/syle-n38cb.XXXXXX)
trap 'rm -rf "$out"' EXIT
flags=(-std=c11 -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined)
cc "${flags[@]}" ../krnl/tests/domain_typed_alias_plan.c ../hv/domain_typed_alias_plan.c ../hv/domain_typed_inventory.c -o "$out/aliases"
cc "${flags[@]}" -DVMX_NESTED_DOMAIN_TEST ../krnl/tests/nested_owner_typed.c ../hv/nested_owner_typed.c ../hvpp/hv/vmx/nested/nested_ept.c ../hvpp/hv/vmx/nested/nested_ept_sparse.c ../hv/nested_owner_pool.c ../hv/domain_typed_lease.c -o "$out/owner"
cc "${flags[@]}" ../krnl/tests/cache_page.c ../hv/cache_page.c -o "$out/host"
cc "${flags[@]}" ../krnl/tests/nested_domain_maintenance.c ../hv/nested_domain.c ../hv/nested_domain_dispatch.c ../hvpp/hv/vmx/nested/nested_vmx.c -o "$out/gate"
cc -g -Wall -Wextra -Werror -fsanitize=address,undefined -DVMX_NESTED_DOMAIN_TEST -I"${EFI_INC:-${EFI_PREFIX:-/usr}/include/efi}" -I"${EFI_INC:-${EFI_PREFIX:-/usr}/include/efi}/x86_64" ../krnl/tests/nested_domain_memory.c ../hv/nested_domain_memory.c ../hvpp/hv/vmx/nested/nested_ept.c -o "$out/setup"
cc "${flags[@]}" -DVMX_NESTED_DOMAIN_TEST -DVMX_NESTED_OWNER_TYPED_TEST -DVMX_NESTED_OWNER_CONTEXT_TEST -DVMX_NESTED_OWNER_TYPED_CONTEXT_TEST ../krnl/tests/nested_owner_typed_contexts.c ../hv/nested_owner_typed.c ../hvpp/hv/vmx/nested/nested_ept.c ../hv/nested_ept_contexts.c ../hvpp/hv/vmx/nested/nested_ept_sparse.c ../hv/nested_owner_pool.c ../hv/domain_typed_lease.c -o "$out/contexts"
cc "${flags[@]}" -DVMX_NESTED_DOMAIN_TEST -DVMX_NESTED_OWNER_TYPED_TEST -DVMX_NESTED_OWNER_CONTEXT_TEST -DVMX_NESTED_OWNER_TYPED_CONTEXT_TEST ../krnl/tests/nested_owner_typed_bootstrap.c ../hv/nested_owner_sparse.c ../hv/nested_owner_typed.c ../hvpp/hv/vmx/nested/nested_ept.c ../hv/nested_ept_contexts.c ../hvpp/hv/vmx/nested/nested_ept_sparse.c ../hv/nested_owner_pool.c ../hv/domain_typed_lease.c -o "$out/bootstrap"
cc "${flags[@]}" ../krnl/tests/domain_typed_lease.c ../hv/domain_typed_lease.c -o "$out/history"
cc "${flags[@]}" -DVMX_NESTED_DOMAIN_TEST -DVMX_NESTED_OWNER_TYPED_TEST -DVMX_NESTED_OWNER_CONTEXT_TEST -DVMX_NESTED_OWNER_TYPED_CONTEXT_TEST -DVMX_NESTED_OWNER_TYPED_DYNAMIC_TEST -DVMX_NESTED_OWNER_EVICT_TEST ../krnl/tests/nested_owner_dynamic_typed.c ../hv/nested_owner_dynamic_typed.c ../hv/nested_owner_sparse.c ../hv/typed_root_registry.c ../hv/typed_root_lease.c ../hv/typed_directory_registry.c ../hv/typed_directory.c ../hvpp/hv/vmx/nested/nested_ept.c ../hv/nested_ept_contexts.c ../hvpp/hv/vmx/nested/nested_ept_sparse.c ../hv/nested_owner_pool.c -o "$out/dynamic"
cc "${flags[@]}" ../krnl/tests/cache_mp_transition.c ../hv/cache_mp_transition.c -o "$out/mptransition"
for t in aliases owner host gate setup contexts bootstrap history dynamic mptransition; do ASAN_OPTIONS=detect_leaks=0 "$out/$t"; done
make -f ../experiments/efi-make/Makefile smp-nested-typed-dynamic
for obj in build/k-nested38cb-guest.o build/k-nested38cb-adapter.o build/k-owner-dynamic-typed.o build/k-owner-typed-dynamic-sparse.o; do
 nm -u "$obj" > "$out/undefined"
 ! grep -E ' (pmm_alloc_page|pmm_free_page|log_text|log_hex|panic|vmx_guest_enter)$' "$out/undefined"
done
set +e
QEMU_CPUS=2 ESP_DIR=build/smp-nested-typed-dynamic-esp timeout 90 scripts/run.sh smoke >build/nested38cb-tcg.log 2>&1
status=$?
set -e
[[ $status == 33 ]]
grep -q 'SMP.N20_BLOCKED CPUID_VMX0' build/nested38cb-tcg.log
! grep -q 'SMP.N38CB_PASS\|PANIC' build/nested38cb-tcg.log
echo 'PASS N38C-B pure typed inventory/lease/owner/current audit and TCG skip; actual MP nested UC requires KVM'
