#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$root/hvpp/hv/vmx/nested/vmx_nested_entry.inc" "$tmp/intercept.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text();a=s.index('static int nested_cache_intercept(');b=s.index('\n}',a)+2
Path(sys.argv[2]).write_text(s[a:b])
PY
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -I"$tmp" \
 "$root/hv/tests/nested_cache_intercept.c" -o "$tmp/test"
"$tmp/test"
