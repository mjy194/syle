#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined \
 "$root/hvpp/tests/page_resources.cpp" "$root/hvpp/hv/host/page_resources.cpp" "$root/hvpp/hv/vmx/ept.cpp" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
