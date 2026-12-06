#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for flags in "" "-DSYLE_NESTED_VMX"; do
 cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined $flags -I"$tmp" -c "$here/msr_exit.c" -o "$tmp/msr_exit.o"
 c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined "$here/../../hvpp/vm/vcpu/instructions.cpp" "$here/../../hvpp/vm/msr_exit.cpp" "$here/../../hvpp/vm/firmware_dispatch.cpp" "$tmp/msr_exit.o" -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
