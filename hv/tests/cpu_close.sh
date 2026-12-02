#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$root/hv/firmware_host_parallel.inc" "$tmp/close.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
a=s.index('static bool fmp_close_ap(')
b=s.index('\n}',a)+2
s=s[a:b]
old='__asm__ volatile("mov %1,%%cr4;mov %%cr4,%0":"=r"(cr4):"r"(ap->session.control.cr4):"memory");'
assert old in s
s=s.replace(old,'cr4=restore_cr4(ap->session.control.cr4);')
Path(sys.argv[2]).write_text(s)
PY
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -I"$tmp" \
 "$root/hv/tests/cpu_close.c" -o "$tmp/test"
"$tmp/test"
