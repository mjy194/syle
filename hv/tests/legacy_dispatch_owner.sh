#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined -I"$here/../../hvpp" "$here/legacy_dispatch_owner.c" "$here/../../hvpp/vm/devices/legacy_dispatch.cpp" "$here/../../hvpp/vm/legacy_disk_runtime.cpp" -o "$build/test"
"$build/test"
