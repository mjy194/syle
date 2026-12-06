#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
for profile in base irq; do
    define=
    if [ "$profile" = irq ]; then define=-DSYLE_WINDOWS_GUEST; fi
    python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
        -fno-sanitize-recover=undefined -ffunction-sections -fdata-sections -Wl,--gc-sections $define "$here/hpet_owner.c" \
        "$here/../../hvpp/vm/devices/hpet.cpp" "$here/../../hvpp/vm/hpet_clock.cpp" "$here/../../hvpp/vm/hpet_runtime.cpp" -o "$build/$profile"
    "$build/$profile"
done
