#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for flags in "" "-DSYLE_FIRMWARE_PERSISTENT" "-DSYLE_WINDOWS_GUEST" "-DSYLE_WINDOWS_GUEST -DSYLE_FIRMWARE_PERSISTENT -DSYLE_TRACE_E1_CR8"; do
 python3 "$here/../../tools/host_cc.py" -std=c11 -DSYLE_TEST_VM_MOCK_CTX -Wall -Wextra -Werror -fsanitize=address,undefined $flags -I"$tmp" "$here/async_exits.c" "$here/../../hvpp/vm/guest_wait.cpp" "$here/../../hvpp/vm/async_exits.cpp" -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
