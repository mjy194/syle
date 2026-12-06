#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -c "$here/../../hvpp/support/compact_trace.cpp" -o "$tmp/compact.o"
for flags in "" "-DSYLE_WINDOWS_GUEST"; do
 python3 "$here/../../tools/host_cc.py" -std=c11 -ffunction-sections -Wl,--gc-sections -Wall -Wextra -Werror -fsanitize=address,undefined $flags "$here/ap_exit_receipt.c" "$here/../../hvpp/vm/ap_runtime.cpp" "$here/../../hvpp/vm/vcpu/events.cpp" "$here/../../hvpp/vm/vcpu/lapic.cpp" "$here/../../hvpp/support/diag.cpp" "$tmp/compact.o" -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
