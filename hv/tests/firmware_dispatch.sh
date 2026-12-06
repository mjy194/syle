#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -I"$root" -c "$root/hv/tests/firmware_dispatch.c" -o "$tmp/test.o"
c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
    "$root/hvpp/vm/exit_dispatch.cpp" "$root/hvpp/vm/firmware_dispatch.cpp" "$tmp/test.o" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
