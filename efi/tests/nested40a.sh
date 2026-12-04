#!/usr/bin/env bash
# N40A production catalog + actual typed registry. Pure; no make/VMX/build edits.
set -euo pipefail
ulimit -c 0
cd "$(dirname "$0")/../.."
out=$(mktemp -d /tmp/syle-nested40a.XXXXXX)
trap 'rm -rf "$out"' EXIT
flags=(-std=c11 -O2 -g -Wall -Wextra -Werror -fsanitize=address,undefined -Ikrnl)
cc "${flags[@]}" hv/nested_root_catalog_test.c hv/nested_root_catalog.c hvpp/hv/vmx/nested/nested_ept.c -o "$out/catalog"
ASAN_OPTIONS=detect_leaks=0 "$out/catalog"
cc "${flags[@]}" hv/nested_root_catalog_registry_test.c hv/nested_root_catalog.c hv/typed_root_registry.c hv/typed_root_lease.c hv/typed_directory_registry.c hv/typed_directory.c hv/nested_owner_pool.c hv/nested_ept_contexts.c hvpp/hv/vmx/nested/nested_ept_sparse.c hvpp/hv/vmx/nested/nested_ept.c -o "$out/registry"
ASAN_OPTIONS=detect_leaks=0 "$out/registry"
python3 efi/tests/nested40a_independent_review.py
echo 'PASS N40A immutable catalog and authoritative owned backing; no VMX runtime claim'
