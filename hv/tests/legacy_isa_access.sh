#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=undefined \
 hv/tests/legacy_isa_access.c hvpp/vm/devices/legacy_isa.c hvpp/vm/devices/pio_adapters.cpp hvpp/vm/devices/pit/channel2.c hvpp/vm/devices/pit/channel0.c hvpp/vm/devices/pic/master.c \
 hvpp/vm/devices/pic/masked.c hvpp/vm/devices/uart/runtime.c hvpp/vm/devices/uart/model.c -o "$build/test"
"$build/test"
