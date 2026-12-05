#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../runtime/firmware.c" "$build/adapter.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text();a=s.index('static bool disk_pic_before(');b=s.index('static bool disk_input(',a)
Path(sys.argv[2]).write_text(s[a:b])
PY
python3 "$here/../../tools/host_cc.py" -DSYLE_FIRMWARE_PERSISTENT -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined -I"$build" -I"$here/../../hvpp" "$here/pic_adapter_owner.c" "$here/../../hvpp/boot/legacy_disk_runtime.cpp" -o "$build/test"
"$build/test"
