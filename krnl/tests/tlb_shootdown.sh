#!/bin/sh
set -eu
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
CXX="${CXX:-g++}"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

$CXX -std=c++20 -g -O1 -pthread -Wall -Wextra -Werror -UNDEBUG \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$ROOT/include" \
    "$ROOT/krnl/tests/tlb_shootdown.cpp" \
    "$ROOT/krnl/cpu/subsystem.cpp" \
    -o "$TMP/tlb_shootdown"
ASAN_OPTIONS=detect_leaks=0 "$TMP/tlb_shootdown"
