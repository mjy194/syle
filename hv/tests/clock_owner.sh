#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
for flags in "" "-DSYLE_WINDOWS_GUEST"; do
python3 "$here/../../tools/host_cc.py" $flags -std=c11 -ffunction-sections -Wl,--gc-sections -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined "$here/clock_owner.c" "$here/../../hvpp/vm/bsp_clock.cpp" -o "$build/test"
"$build/test"
done
