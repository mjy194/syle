#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
for flags in "" "-DSYLE_WINDOWS_GUEST"; do
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror $flags \
 -fsanitize=undefined -fno-sanitize-recover=undefined -I"$build" \
 "$here/retiring_io_dispatch.c" "$here/../../hvpp/vm/devices/platform_chipset.cpp" "$here/../../hvpp/mach/boot_storage.cpp" -o "$build/test"
"$build/test"
done
