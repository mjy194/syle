#!/bin/sh
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 "$syle_test_root/tools/host_cc.py" -std=c11 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -fsanitize=undefined     -fno-sanitize-recover=undefined "$here/hpet_delivery.c"     "$here/../../hvpp/vm/hpet_runtime.cpp" "$here/../../hvpp/vm/devices/hpet.cpp" "$here/../../hvpp/vm/vmem/guest_mmio_mov.cpp" -o "$build/test"
"$build/test"
