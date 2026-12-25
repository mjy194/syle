#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -f "$tmp/memory_service"; rmdir "$tmp"' EXIT
"${CXX:-c++}" -std=c++20 -O1 -g -Wall -Wextra -Werror -fno-omit-frame-pointer \
    -fsanitize=address,undefined -fno-sanitize-recover=all -no-pie -DPMM_TEST_PHYS_BITS=48 \
    krnl/tests/memory_service.cpp krnl/mem/memory.cpp krnl/paging/page.cpp -o "$tmp/memory_service"
"$tmp/memory_service"
