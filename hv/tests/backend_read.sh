#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$root/hv/linux_vcpu_backend.c" "$tmp/read.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text();a=s.index('bool lvb_read(');b=s.index('\n}',a)+2;s=s[a:b]
old='__asm__ volatile("vmread %2,%1;setna %0":"=qm"(bad),"=r"(value):"r"((uint64_t)f):"cc","memory");'
assert old in s
Path(sys.argv[2]).write_text(s.replace(old,'bad=mock_read(f,&value);'))
PY
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -I"$tmp" \
 "$root/hv/tests/backend_read.c" -o "$tmp/test"
"$tmp/test"
