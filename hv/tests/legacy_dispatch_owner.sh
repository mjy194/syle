#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../firmware_disk_observe.inc" "$build/adapter.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text();a=s.index('static bool disk_legacy_io(');b=s.index('static bool disk_pic_before(',a)
Path(sys.argv[2]).write_text(s[a:b])
PY
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined -I"$build" "$here/legacy_dispatch_owner.c" -o "$build/test"
"$build/test"
