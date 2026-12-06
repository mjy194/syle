#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -DSYLE_FIRMWARE_PERSISTENT -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined -ffunction-sections -fdata-sections -Wl,--gc-sections -I"$here/../../hvpp" "$here/pic_adapter_owner.c" "$here/../../hvpp/vm/legacy_disk_runtime.cpp" "$here/../../hvpp/vm/devices/legacy_pic_adapter.cpp" -o "$build/test"
"$build/test"
