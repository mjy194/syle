#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$here/../runtime/firmware.c" "$tmp/cr_exit.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
a=s[s.index('static inline bool firmware_instruction_admit'):s.index('static struct syle_bsp_exit_ops firmware_bsp_ops(')]
b=s[s.index('static bool firmware_cr_exit'):s.index('static bool firmware_io_exit')]
Path(sys.argv[2]).write_text(a+b)
PY
for flags in "" "-DSYLE_WINDOWS_GUEST"; do
 cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined $flags -I"$tmp" "$here/cr_exit.c" -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
