#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/.." "$build/adapter.inc" <<'PY'
from pathlib import Path
import sys
root=Path(sys.argv[1])
s=(root/'firmware_persistent_observe.inc').read_text()
a=s.index('static void persistent_job(void*);')
b=s.index('#endif\nstruct persistent_platform_access',a)
parts=[s[a:b]]
s=(root/'firmware_managed.inc').read_text()
a=s.index('static bool persistent_checkpoint(')
b=s.index('#include "firmware_boot_perf.inc"',a)
parts.append(s[a:b])
Path(sys.argv[2]).write_text('\n'.join(parts))
PY
${CC:-cc} -std=c11 -Wall -Wextra -Werror -DSYLE_FIRMWARE_PERSISTENT \
 -fsanitize=undefined -fno-sanitize-recover=undefined -I"$build" \
 "$here/block_work_owner.c" "$here/../../hvpp/vm/devices/virtio_blk/work.c" -o "$build/test"
"$build/test"
