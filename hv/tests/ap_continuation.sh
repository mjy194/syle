#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for flags in "" "-DSYLE_NESTED_VMX" "-DSYLE_WINDOWS_GUEST -DSYLE_HOST_PARALLEL" "-DSYLE_RUNTIME_SMP"; do
 python3 "$here/../../tools/host_cc.py" -std=c11 -DSYLE_AP_CONTINUATION_TEST -ffunction-sections -Wl,--gc-sections -Wall -Wextra -Werror -fsanitize=address,undefined $flags "$here/ap_continuation.c" "$here/../mach_profile.c" "$here/../../hvpp/vm/ap_runtime.cpp" -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
