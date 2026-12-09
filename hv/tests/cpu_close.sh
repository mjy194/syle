#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 "$root/hv/tests/cpu_close.c" "$root/hvpp/hv/host/host_parallel.cpp" -o "$tmp/test"
"$tmp/test"
