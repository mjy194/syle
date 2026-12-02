#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../firmware_persistent_observe.inc" "$build/adapter.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
a=s.index('static bool persistent_init(')
b=s.index('#include "firmware_disk_observe.inc"',a)
Path(sys.argv[2]).write_text(s[a:b])
PY
for flags in "" "-DSYLE_BOOT_PERF"; do
${CC:-cc} -std=c11 -Wall -Wextra -Werror -DSYLE_FIRMWARE_PERSISTENT $flags \
 -fsanitize=undefined -fno-sanitize-recover=undefined -I"$build" \
 "$here/block_binding_owner.c" -o "$build/test"
"$build/test"
done
