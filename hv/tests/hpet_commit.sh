#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -fsanitize=undefined \
    -fno-sanitize-recover=undefined "$here/hpet_commit.c" \
    "$here/../../hvpp/vm/hpet_runtime.cpp" "$here/../../hvpp/vm/vmem/guest_mmio_mov.cpp" "$here/../../hvpp/vm/devices/hpet.cpp" "$here/../../hvpp/vm/vcpu/state.cpp" "$here/../../hvpp/hv/hvcpu.cpp" -o "$build/test"
"$build/test"
