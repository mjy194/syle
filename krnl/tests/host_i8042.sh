#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$here/../host_i8042.c" "$tmp/write_impl.h" <<'PY'
import sys
from pathlib import Path
s=Path(sys.argv[1]).read_text()
Path(sys.argv[2]).write_text(s[s.index('static bool write_port'):s.index('bool host_i8042_write_command')])
PY
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -I"$tmp" "$here/host_i8042.c" -o "$tmp/test"
"$tmp/test"
