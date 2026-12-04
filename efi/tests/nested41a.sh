#!/usr/bin/env bash
# Pure N41A; no build/ESP changes, VMX, hardware invalidation or retirement claim.
set -euo pipefail
ulimit -c 0
cd "$(dirname "$0")/../.."
out=$(mktemp -d /tmp/syle-nested41a.XXXXXX)
trap 'rm -rf "$out"' EXIT
flags=(-std=c11 -O2 -g -Wall -Wextra -Werror -pthread -fsanitize=address,undefined -Ikrnl)
cc "${flags[@]}" hv/nested_atomic_catalog_test.c hv/nested_atomic_catalog.c hv/nested_root_catalog.c hv/nested_ept_atomic.c hv/ad_updater_gate.c hvpp/hv/vmx/nested/nested_ept.c hvpp/hv/vmx/nested/nested_ept_sparse.c -o "$out/catalog"
ASAN_OPTIONS=detect_leaks=0 "$out/catalog"
python3 efi/tests/nested41a_independent_review.py
echo 'PASS N41A atomic catalog/whole-operation substrate; no VMX runtime integration'
