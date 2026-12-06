#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined -I"$here/../../hvpp" "$here/pit2_owner.c" \
 "$here/../../hvpp/vm/devices/legacy_runtime.cpp" "$here/../../hvpp/vm/devices/pit/channel2.c" "$here/../../hvpp/vm/devices/pio_adapters.cpp" "$here/../../hvpp/vm/devices/legacy_isa.c" "$here/../../hvpp/vm/devices/pit/channel0.c" "$here/../../hvpp/vm/devices/pic/master.c" "$here/../../hvpp/vm/devices/pic/masked.c" "$here/../../hvpp/vm/devices/uart/runtime.c" "$here/../../hvpp/vm/devices/uart/model.c" "$here/../../hvpp/vm/legacy_disk_runtime.cpp" -o "$build/test"
"$build/test"
