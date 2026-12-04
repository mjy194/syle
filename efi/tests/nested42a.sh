#!/usr/bin/env bash
# N42A source-only production maintenance protocol. No VMX/ESP claim.
set -euo pipefail
ulimit -c 0
cd "$(dirname "$0")/../.."
out=$(mktemp -d /tmp/syle-nested42a.XXXXXX)
trap 'rm -rf "$out"' EXIT
python3 efi/tests/nested42a_freestanding.py
sources=(hv/typed_root_atomic_maintenance_test.c hv/typed_root_atomic.c hv/typed_root_registry.c hv/typed_root_local_provider.c hv/typed_root_lease.c hv/typed_directory_registry.c hv/typed_directory.c hv/nested_owner_pool.c hv/nested_ept_contexts.c hvpp/hv/vmx/nested/nested_ept_sparse.c hvpp/hv/vmx/nested/nested_ept.c hv/nested_atomic_catalog.c hv/nested_root_catalog.c hv/nested_ept_atomic.c hv/ad_updater_gate.c)
cc -std=c11 -O2 -g -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -Ikrnl "${sources[@]}" -o "$out/maintenance"
ASAN_OPTIONS=detect_leaks=0 "$out/maintenance"
python3 efi/tests/nested42a_independent_review.py
echo 'PASS N42A production AD-only maintenance; physical hooks are mocks'
