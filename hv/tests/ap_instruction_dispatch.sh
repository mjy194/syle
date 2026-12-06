#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for flags in "" "-DSYLE_WINDOWS_GUEST" "-DSYLE_NESTED_VMX" "-DSYLE_WINDOWS_GUEST -DSYLE_NESTED_VMX"; do
 cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined $flags -I"$tmp" -c "$here/ap_instruction_dispatch.c" -o "$tmp/test.o"
 c++ -DSYLE_AP_NATIVE_ENTRY -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined "$here/../../hvpp/vm/vcpu/instructions.cpp" "$tmp/test.o" "$here/../../hvpp/vm/ap_instruction_route.cpp" -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
