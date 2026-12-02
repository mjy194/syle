#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../firmware_disk_observe.inc" "$build/adapter.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text();a=s.index('static bool disk_pic_before(');b=s.index('static bool disk_input(',a)
Path(sys.argv[2]).write_text(s[a:b])
PY
${CC:-cc} -DSYLE_FIRMWARE_PERSISTENT -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined -I"$build" "$here/pic_adapter_owner.c" -o "$build/test"
"$build/test"
