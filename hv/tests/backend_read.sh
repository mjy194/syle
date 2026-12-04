#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$root/hvpp/hv/vmx/vmx_native.cpp" "$tmp/read.inc" <<'PY'
from pathlib import Path
import sys, re, textwrap
source = Path(sys.argv[1]).read_text()
match = re.search(r"(?m)^([ \t]*)bool lvb_read\(", source)
assert match
start = match.start()
end = source.index("\n" + match[1] + "}", start) + len(match[1]) + 2
snippet = textwrap.dedent(source[start:end])
snippet, count = re.subn(r'__asm__ volatile\("vmread[^;]+;setna[^;]+;', 'bad=mock_read(f,&value);', snippet)
assert count == 1
Path(sys.argv[2]).write_text(snippet)
PY
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -I"$tmp" \
 "$root/hv/tests/backend_read.c" -o "$tmp/test"
"$tmp/test"
