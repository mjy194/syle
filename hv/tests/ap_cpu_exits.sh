#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$here/../firmware_ap_start.inc" "$tmp/ap_cpu_exits.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
a=s[s.index('static bool firmware_ap_cr_exit'):s.index('static bool firmware_ap_cache_exit')]
b=s[s.index('static bool firmware_ap_halt_exit'):s.index('static bool firmware_ap_pause_exit')]
Path(sys.argv[2]).write_text((a+b).replace('firmware_ap.execution','execution'))
PY
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -I"$tmp" "$here/ap_cpu_exits.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
