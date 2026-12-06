#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
for flags in "" "-DSYLE_WINDOWS_GUEST"; do
python3 "$here/../../tools/host_cc.py" $flags -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined -ffunction-sections -fdata-sections -Wl,--gc-sections -I"$here/../../hvpp" "$here/pic_route_owner.c" "$here/../../hvpp/vm/vcpu/state.cpp" "$here/../../hvpp/hv/hvcpu.cpp" "$here/../../hvpp/vm/legacy_disk_runtime.cpp" "$here/../../hvpp/vm/devices/legacy_pic_adapter.cpp" -o "$build/test"
"$build/test"
done
