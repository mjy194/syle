#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "${tmp:?}"' EXIT HUP INT TERM
${CXX:-g++} -std=c++20 -O1 -Wall -Wextra -Werror -fno-rtti -fno-exceptions -no-pie \
    -fsanitize=address,undefined -fno-sanitize-recover=all -DSYLE_KERNEL \
    hvpp/tests/umach_rollback.cpp hvpp/mach/umach.cpp -o "$tmp/umach_rollback"
ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0} "$tmp/umach_rollback"
echo 'umach: empty rollback, retained failures and out-of-order reuse PASS'
