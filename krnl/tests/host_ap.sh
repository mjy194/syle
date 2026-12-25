#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
${CXX:-c++} -std=c++20 -DSYLE_HOST_SMP -Wall -Wextra -Werror -fsanitize=address,undefined \
    -fno-sanitize-recover=all "$here/host_ap.cpp" "$here/../cpu/ap.cpp" -o "$build/test"
for mode in 0 1 2 3 4 5 6 7; do "$build/test" "$mode" 0; done
for fail in 1 2 3 4 5 6 7 8; do "$build/test" 0 "$fail"; done
echo 'C++ AP entry, INIT/SIPI sequence, failures and bounded wait PASS'
