#!/bin/sh
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
for flags in '' '-DSYLE_WINDOWS_GUEST'; do
    python3 "$syle_test_root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined         -fno-sanitize-recover=undefined $flags         "$here/device_mov.c" "$here/../../hvpp/boot/hpet_runtime.cpp" "$here/../../hvpp/vm/vmem/guest_mmio_mov.cpp" -o "$build/test"
    "$build/test"
done
