#!/bin/sh
set -eu
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
CXX="${CXX:-g++}"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

$CXX -std=c++20 -g -O1 -Wall -Wextra -Werror -UNDEBUG \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$ROOT/include" \
    "$ROOT/krnl/tests/vtd_multi_domain.cpp" \
    -o "$TMP/vtd_multi_domain"
ASAN_OPTIONS=detect_leaks=0 "$TMP/vtd_multi_domain"
