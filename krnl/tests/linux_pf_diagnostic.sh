#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
b=$(mktemp -d);trap 'rm -rf "$b"' EXIT HUP INT TERM
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined tests/linux_pf_diagnostic.c ../hv/linux_pf_diagnostic.c ../hv/linux_pt_diag.c -o "$b/test"
ASAN_OPTIONS=detect_leaks=0 "$b/test"
