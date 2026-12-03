#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$here/../firmware_ap_start.inc" "$tmp/continuation.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
Path(sys.argv[2]).write_text(s[s.index('struct firmware_ap_continuation'):s.index('static bool firmware_ap_sample')])
PY
for flags in "" "-DSYLE_M2_NESTED" "-DSYLE_M2_WINDOWS -DSYLE_M2_HOST_PARALLEL" "-DSYLE_M2_RUNTIME_SMP"; do
 cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined $flags -I"$tmp" "$here/ap_continuation.c" -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
