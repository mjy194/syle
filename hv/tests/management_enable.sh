#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$root/krnl/ring3.c" "$tmp/runtime.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
a=s.index('static __attribute__((noreturn)) void runtime(void) {')
b=s.index('\n}',a)+2
Path(sys.argv[2]).write_text(s[a:b])
PY
for config in managed diagnostic; do
 flags=''
 if [ "$config" = managed ]; then flags='-DSYLE_FIRMWARE_MANAGED'; fi
 ${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined $flags -I"$tmp" \
 "$root/hv/tests/management_enable.c" -o "$tmp/test"
 "$tmp/test"
done
