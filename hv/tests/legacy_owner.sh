#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
for flags in "" "-DSYLE_WINDOWS_GUEST"; do
python3 tools/host_cc.py $flags -Ihvpp -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined hv/tests/legacy_owner.c hvpp/vm/devices/legacy_isa.c hvpp/vm/devices/pio_adapters.cpp hvpp/vm/devices/pit/channel2.c \
 hvpp/vm/devices/pit/channel0.c hvpp/vm/devices/pic/master.c hvpp/vm/devices/pic/masked.c hvpp/vm/devices/uart/runtime.c \
 hvpp/vm/devices/uart/model.c hvpp/vm/legacy_disk_runtime.cpp hvpp/vm/devices/legacy_runtime.cpp -o "$build/test"
"$build/test"
done
