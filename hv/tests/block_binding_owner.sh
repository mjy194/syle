#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
for flags in "" "-DSYLE_BOOT_PERF"; do
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -DSYLE_FIRMWARE_PERSISTENT $flags \
 -fsanitize=undefined -fno-sanitize-recover=undefined \
 "$here/block_binding_owner.c" "$here/../../hvpp/boot/persistent_runtime.cpp" -o "$build/test"
"$build/test"
done
