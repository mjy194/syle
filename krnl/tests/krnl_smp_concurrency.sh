#!/bin/sh
set -eu
ROOT="$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)"
CXX="${CXX:-g++}"
TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

SRCS="
$ROOT/krnl/tests/krnl_smp_concurrency.cpp
$ROOT/krnl/acpi/acpi.cpp
$ROOT/krnl/cpu/subsystem.cpp
$ROOT/krnl/mem/memory.cpp
$ROOT/krnl/diag/diag.cpp
$ROOT/krnl/devices/dev.cpp
"

# 1. ASan + UBSan multi-threaded concurrency test
$CXX -std=c++20 -g -O1 -pthread -Wall -Wextra -Werror -UNDEBUG \
    -fsanitize=address,undefined -fno-sanitize-recover=all \
    -I"$ROOT/include" $SRCS -o "$TMP/krnl_smp_asan"
ASAN_OPTIONS=detect_leaks=0 "$TMP/krnl_smp_asan"

# 2. ThreadSanitizer verification (when TSan runtime is available)
if $CXX -std=c++20 -g -O1 -pthread -Wall -Wextra -Werror -UNDEBUG \
    -fsanitize=thread -fno-sanitize-recover=all \
    -I"$ROOT/include" $SRCS -o "$TMP/krnl_smp_tsan" 2>/dev/null; then
    "$TMP/krnl_smp_tsan"
    echo "PASS krnl_smp_concurrency: ASan/UBSan + TSan"
else
    echo "PASS krnl_smp_concurrency: ASan/UBSan (TSan unavailable in toolchain)"
fi
