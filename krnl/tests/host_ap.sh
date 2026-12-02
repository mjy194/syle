#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
    -fno-sanitize-recover=undefined "$here/host_ap.c" \
    "$here/../host_ap.c" -o "$build/test"
for mode in 0 1 2 3 4 5; do "$build/test" "$mode"; done
