#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=undefined \
 hv/tests/legacy_isa_access.c hv/platform/legacy_isa.c hvpp/vm/devices/pio_adapters.cpp hv/devices/pit/channel2.c hv/devices/pit/channel0.c hv/devices/pic/master.c \
 hv/devices/pic/masked.c hv/devices/uart/runtime.c hv/devices/uart/model.c -o "$build/test"
"$build/test"
