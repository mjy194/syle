#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/.." "$build/adapter.inc" <<'PY'
from pathlib import Path
import sys
root=Path(sys.argv[1])
s=(root/'runtime/firmware.c').read_text()
a=s.index('static bool persistent_checkpoint(')
b=s.index('#include "../firmware_boot_perf.inc"',a)
Path(sys.argv[2]).write_text(s[a:b])
PY
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -DSYLE_FIRMWARE_PERSISTENT \
 -fsanitize=undefined -fno-sanitize-recover=undefined -I"$build" \
 "$here/block_work_owner.c" "$here/../../hvpp/boot/persistent_runtime.cpp" "$here/../../hvpp/vm/devices/virtio_blk/work.c" -o "$build/test"
"$build/test"
