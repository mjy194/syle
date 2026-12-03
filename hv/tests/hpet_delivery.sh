#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../firmware_hpet.inc" "$build/pulse.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
a=s.index('struct firmware_hpet_route {')
b=s.index('static bool firmware_hpet_tick(',a)
Path(sys.argv[2]).write_text(s[a:b])
PY
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
    -fno-sanitize-recover=undefined -I"$build" "$here/hpet_delivery.c" \
    "$here/../../hvpp/vm/devices/hpet.cpp" -o "$build/test"
"$build/test"
