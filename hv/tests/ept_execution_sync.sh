#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
 "$root/hv/tests/ept_execution_sync.c" "$root/hvpp/vm/vmem/execution_sync.cpp" "$root/hvpp/hv/host/host_parallel.cpp" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
