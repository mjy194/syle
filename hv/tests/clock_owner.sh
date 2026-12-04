#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../runtime/firmware.c" "$build/adapter.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text();a=s.index('static bool vm_tsc_source_ready(');b=s.index('static bool tsc_source_ready(',a);c=s.index('static bool vm_clock_sync(');d=s.index('static bool clock_sync(',c)
Path(sys.argv[2]).write_text(s[a:b]+s[c:d])
PY
for flags in "" "-DSYLE_WINDOWS_GUEST"; do
${CC:-cc} $flags -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined -I"$build" "$here/clock_owner.c" -o "$build/test"
"$build/test"
done
