#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
san=(-g -Wall -Wextra -Werror -fsanitize=address,undefined)
cc "${san[@]}" ../krnl/tests/nested_domain.c ../hv/nested_domain.c -o build/nested-domain-test
cc "${san[@]}" ../krnl/tests/nested_domain_dispatch.c ../hv/nested_domain_dispatch.c ../hv/nested_domain.c ../hvpp/hv/vmx/nested/nested_vmx.c -o build/nested-domain-dispatch-test
cc "${san[@]}" ../krnl/tests/nested_domain_profile.c ../hv/nested_profile.c ../hvpp/hv/vmx/nested/nested_vmx.c -o build/nested-domain-profile-test
cc "${san[@]}" -DVMX_NESTED_DOMAIN_TEST -I"${EFI_INC:-${EFI_PREFIX:-/usr}/include/efi}" -I"${EFI_INC:-${EFI_PREFIX:-/usr}/include/efi}/x86_64" ../krnl/tests/nested_domain_memory.c ../hv/nested_domain_memory.c ../hvpp/hv/vmx/nested/nested_ept.c -o build/nested-domain-memory-test
for t in nested-domain-test nested-domain-dispatch-test nested-domain-profile-test nested-domain-memory-test; do ASAN_OPTIONS=detect_leaks=0 "build/$t"; done
# Tie the private-counter fixture test to the adapter's completion address.
grep -Fq 'if(*(uint64_t *)ram(f,config_gpa+0x820)!=2)break;' ../hv/nested_guest.c
! grep -Fq 'if(*(uint64_t *)ram(f,0xc820)!=2)break;' ../hv/nested_guest.c
cc "${san[@]}" ../krnl/tests/nested_owner_pool.c ../hv/nested_owner_pool.c -o build/nested-owner-pool-test
ASAN_OPTIONS=detect_leaks=0 build/nested-owner-pool-test
cc "${san[@]}" ../krnl/tests/nested_local_invept.c ../hvpp/hv/vmx/nested/nested_local_invept.c -o build/nested-local-invept-test
ASAN_OPTIONS=detect_leaks=0 build/nested-local-invept-test
cc "${san[@]}" ../krnl/tests/nested_owner_contexts.c ../hv/nested_owner_pool.c ../hv/nested_ept_contexts.c ../hvpp/hv/vmx/nested/nested_ept_sparse.c -o build/nested-owner-contexts-test
ASAN_OPTIONS=detect_leaks=0 build/nested-owner-contexts-test
make -f ../experiments/efi-make/Makefile smp-nested-owner-evict
for obj in build/k-nested34c2-guest.o build/k-nested34c2-adapter.o build/k-owner-context-sparse.o build/k-owner-pool.o; do
 nm -u "$obj" >"$obj.undefined"
 ! grep -E ' (pmm_alloc_page|pmm_free_page|log_text|log_hex|panic|vmx_guest_enter)$' "$obj.undefined"
done
nm -u build/k-nested34c2-adapter.o >build/nested34c2-dispatch-symbols.log
grep -q nested_domain_dispatch_execute build/nested34c2-dispatch-symbols.log
grep -q nested_domain_dispatch_physical_enter build/nested34c2-dispatch-symbols.log
grep -q nested_domain_dispatch_physical_leave build/nested34c2-dispatch-symbols.log
set +e
QEMU_CPUS=2 ESP_DIR=build/smp-nested-owner-evict-esp timeout 90 scripts/run.sh smoke >build/nested34c2-tcg.log 2>&1
status=$?
set -e
[[ $status == 33 ]]
grep -q 'SMP.N20_BLOCKED CPUID_VMX0' build/nested34c2-tcg.log
! grep -q 'SMP.N34C2_PASS\|PANIC' build/nested34c2-tcg.log
echo 'PASS N34C2 domain dispatch/mapping/profile/TCG skip; shared-domain hardware requires KVM'
