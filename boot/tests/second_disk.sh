#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "${tmp:?}"' EXIT
flags='-O1 -Wall -Wextra -Werror -DSYLE_MULTI_VM -fsanitize=address,undefined -fno-sanitize-recover=all -ffunction-sections -fdata-sections'
${CC:-cc} -std=c11 $flags -c krnl/devices/host_block.c -o "$tmp/block.o"
${CXX:-c++} -std=c++20 $flags boot/tests/second_disk.cpp krnl/mem/memory.cpp "$tmp/block.o" \
    -Wl,--gc-sections -o "$tmp/check"
ASAN_OPTIONS=detect_leaks=0 "$tmp/check"
