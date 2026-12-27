#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "${tmp:?}"' EXIT
flags='-O1 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all -ffunction-sections -fdata-sections'
for capability in '' -DSYLE_DOMAIN_PROBE; do
    ${CC:-cc} -std=c11 $flags $capability boot/tests/runtime_profile.c -o "$tmp/profile-c"
    ${CXX:-c++} -std=c++20 $flags $capability -x c++ boot/tests/runtime_profile.c -o "$tmp/profile-cxx"
    ASAN_OPTIONS=detect_leaks=0 "$tmp/profile-c"
    ASAN_OPTIONS=detect_leaks=0 "$tmp/profile-cxx"
done
echo 'Runtime profile: ordinary and fixed probe admission, CREATE widths (C11/C++20) PASS'
${CC:-cc} -std=c11 $flags -c krnl/devices/host_block.c -o "$tmp/block.o"
${CXX:-c++} -std=c++20 $flags boot/tests/second_disk.cpp krnl/mem/memory.cpp "$tmp/block.o" \
    -Wl,--gc-sections -o "$tmp/check"
# The PMM is initialized exactly once per process.
ASAN_OPTIONS=detect_leaks=0 "$tmp/check" pair
ASAN_OPTIONS=detect_leaks=0 "$tmp/check"
python3 boot/tests/pool_launch.py
