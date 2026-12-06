#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
here="$root/hvpp/support"
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -c "$here/compact_trace.cpp" -o "$tmp/compact.o"
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -ffreestanding -fno-exceptions -fno-rtti     -DSYLE_DIAG_CAPTURE -fsanitize=address,undefined "$here/diag.cpp" "$root/hvpp/mach/firmware_reports.cpp" "$root/hvpp/tests/diag.cpp" "$tmp/compact.o" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
printf '%s\n' 'diag: observation, stage, first exit, IRQ history, display edges, failure and disabled paths PASS'
