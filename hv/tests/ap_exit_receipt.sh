#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$here/../firmware_ap_start.inc" "$tmp/collect.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
Path(sys.argv[2]).write_text(s[s.index('static bool firmware_ap_collect_exit'):s.index('static enum vm_exit_action firmware_ap_dispatch_cb')])
PY
for flags in "" "-DSYLE_WINDOWS_GUEST"; do
 cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined $flags -I"$tmp" "$here/ap_exit_receipt.c" -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
