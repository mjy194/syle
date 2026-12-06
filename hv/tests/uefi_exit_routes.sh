#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined  -fno-sanitize-recover=all -ffunction-sections -fdata-sections -Wl,--gc-sections "$here/uefi_exit_routes.c" "$here/../../hvpp/vm/uefi_exits.cpp" "$here/../../hvpp/vm/bus.cpp"  "$here/../../hvpp/vm/firmware_dispatch.cpp" -o "$tmp/test"
"$tmp/test"
