#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
for flags in "" "-DSYLE_WINDOWS_GUEST"; do
python3 tools/host_cc.py $flags -Ihvpp -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined hv/tests/legacy_owner.c hvpp/vm/devices/legacy_isa.cpp hvpp/vm/devices/pio_adapters.cpp hvpp/vm/devices/pit/channel2.cpp \
 hvpp/vm/devices/pit/channel0.cpp hvpp/vm/devices/pic/master.cpp hvpp/vm/devices/pic/masked.cpp hvpp/vm/devices/uart/runtime.cpp \
 hvpp/vm/devices/uart/model.cpp hvpp/vm/legacy_disk_runtime.cpp hvpp/vm/devices/legacy_runtime.cpp -o "$build/test"
"$build/test"
done
