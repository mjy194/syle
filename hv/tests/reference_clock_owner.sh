#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
for flags in "" "-DSYLE_WINDOWS_GUEST"; do
python3 "$here/../../tools/host_cc.py" $flags -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined "$here/reference_clock_owner.c" "$here/../../hvpp/hv/host/reference_clock.cpp" "$here/../../hvpp/hv/host/host_reference_clock.cpp" -o "$build/test"
"$build/test"
done
