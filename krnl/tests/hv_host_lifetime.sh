#!/bin/sh
set -eu
cd "$(dirname "$0")"
bin=$(mktemp)
trap 'rm -f "$bin"' EXIT
"${CXX:-c++}" -std=c++20 -O1 -Wall -Wextra -Werror -fno-omit-frame-pointer -no-pie \
    -fsanitize=address,undefined -fno-sanitize-recover=all hv_host_lifetime.cpp -o "$bin"
ASAN_OPTIONS=detect_leaks=0:detect_stack_use_after_return=1 "$bin"
