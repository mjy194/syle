#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../firmware_hpet.inc" "$build/device_mov.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
end=s.index('\n#ifdef SYLE_WINDOWS_GUEST\n#include "firmware_windows_irq.inc"')
Path(sys.argv[2]).write_text(s[:end])
PY
for flags in '' '-DSYLE_WINDOWS_GUEST'; do
    ${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
        -fno-sanitize-recover=undefined $flags -I"$build" \
        "$here/device_mov.c" "$here/../guest_mmio_mov.c" -o "$build/test"
    "$build/test"
done
