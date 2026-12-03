#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$here/../runtime/firmware.c" "$tmp/burst_adapters.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
a=s[s.index('struct fmg_nested_burst'):s.index('struct fmg_primary_entry')]
a=a[:a.rindex('#endif')]
b=s[s.index('static bool fmg_clock_burst_eligible'):s.index('static enum vm_round_outcome fmg_complete_peers')]
Path(sys.argv[2]).write_text(a+'\n#ifdef SYLE_M2_DUAL_VCPU\n'+b)
PY
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -I"$tmp" "$here/burst_adapters.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
