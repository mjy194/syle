#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$here/../devices/virtio_blk/xhci_bot.c" "$tmp/buffers.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text();a=s.index('static bool xhci_prepare_buffers(')
Path(sys.argv[2]).write_text(s[a:s.index('\nbool syle_xhci_bind(',a)])
PY
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -I"$tmp" "$here/xhci_buffers.c" -o "$tmp/test"
"$tmp/test"
