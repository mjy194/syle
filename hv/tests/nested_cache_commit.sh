#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$root/hv/firmware_nested_entry.inc" "$tmp/commit.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text();a=s.index('struct nested_cache_effect {');b=s.index('\n#ifdef SYLE_KERNEL_DEBUG_NESTED\nstatic void fmg_debug_nested_exit',a)
Path(sys.argv[2]).write_text(s[a:b])
PY
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -DSYLE_M2_WINDOWS -I"$tmp" \
 "$root/hv/tests/nested_cache_commit.c" "$root/hv/firmware_wbinvd.c" -o "$tmp/test"
"$tmp/test"
