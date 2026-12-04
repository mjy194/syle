#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -DLVB_HOST_TEST -fsanitize=undefined \
 "$root/hvpp/hv/vmx/vmx_native.cpp" "$root/hv/tests/backend_capture.c" -o "$tmp/test"
"$tmp/test"
