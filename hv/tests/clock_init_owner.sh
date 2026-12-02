#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../runtime/firmware.c" "$build/adapter.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text();a=s.index('static bool clock_init(');b=s.index('static bool vm_clock_sync(',a)
Path(sys.argv[2]).write_text(s[a:b])
PY
for flags in "" "-DSYLE_M2_FAST_REFERENCE"; do
${CC:-cc} $flags -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined -I"$build" "$here/clock_init_owner.c" \
 "$here/../firmware_timer_100m.c" "$here/../firmware_timer_100m_mmio.c" -o "$build/test"
"$build/test"
done
