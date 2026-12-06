#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
for flags in "" "-DSYLE_WINDOWS_GUEST"; do
python3 "$here/../../tools/host_cc.py" $flags -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined -ffunction-sections -fdata-sections -Wl,--gc-sections -I"$here/../../hvpp" "$here/uart_outs_owner.c" "$here/../../hvpp/vm/legacy_disk_runtime.cpp" "$here/../../hvpp/vm/devices/uart_exit_adapter.cpp" -o "$build/test"
"$build/test"
done
