#!/bin/sh
# Host-only production context/sparse transaction contract checks.
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 ../tools/host_cc.py -std=c11 -O2 -g -Wall -Wextra -Werror \
    -fsanitize=address,undefined -fno-pie -no-pie \
    ../hv/nested_context_transactions_test.c ../hv/nested_ept_contexts.c ../hvpp/hv/vmx/nested/nested_ept_sparse.cpp \
    -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 UBSAN_OPTIONS=halt_on_error=1 "$tmp/test"
