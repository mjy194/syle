#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=undefined \
 hv/tests/legacy_isa_access.c hv/platform/legacy_isa.c hv/vcpu/legacy_io.c hv/devices/pit/channel0.c hv/devices/pic/master.c \
 hv/devices/pic/masked.c hv/devices/uart/runtime.c hv/devices/uart/model.c -o "$build/test"
"$build/test"
