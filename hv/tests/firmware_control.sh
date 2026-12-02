#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../firmware_managed.inc" "$build/callbacks.inc" <<'PY'
from pathlib import Path
import sys
s = Path(sys.argv[1]).read_text()
a = s.index('static int fmg_send(')
b = s.index('static const struct guest_backend', a)
Path(sys.argv[2]).write_text(s[a:b])
PY
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
    -fno-sanitize-recover=undefined -I"$build" "$here/firmware_control.c" -o "$build/test"
"$build/test"
