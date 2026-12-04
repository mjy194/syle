#!/bin/sh
set -eu
syle_cache_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$root/hv/runtime/firmware_nested_runtime.inc" "$tmp/commit.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text();a=s.index('struct nested_cache_effect {');b=s.index('\n#ifdef SYLE_KERNEL_DEBUG_NESTED\nstatic void fmg_debug_nested_exit',a)
Path(sys.argv[2]).write_text(s[a:b])
PY
python3 "$syle_cache_root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -DSYLE_WINDOWS_GUEST -I"$tmp" \
 "$root/hv/tests/nested_cache_commit.c" "$root/hvpp/vm/vcpu/ext/cache.cpp" -o "$tmp/test"
"$tmp/test"
