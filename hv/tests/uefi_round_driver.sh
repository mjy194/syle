#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fno-sanitize-recover=all -fsanitize=address,undefined \
    "$root/hvpp/tests/uefi_round_driver.cpp" "$root/hvpp/vm/uefi_round_driver.cpp" -o "$tmp/test"
ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0} "$tmp/test"
echo "UEFI round driver: peer budget, 128-CPU mask, nested cadence, primary routing and failure retention PASS"
