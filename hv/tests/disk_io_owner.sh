#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../firmware_disk_observe.inc" "$build/adapter.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
a=s.index('static bool disk_port(');b=s.index('static bool disk_dispatch(',a)
Path(sys.argv[2]).write_text(s[a:b])
PY
${CC:-cc} -std=c11 -Wall -Wextra -Werror -DSYLE_FIRMWARE_PERSISTENT -DSYLE_BOOT_PERF \
 -fsanitize=undefined -fno-sanitize-recover=undefined -I"$build" \
 "$here/disk_io_owner.c" "$here/../../hvpp/vm/devices/virtio_blk/rw_transport.c" \
 "$here/../../hvpp/vm/devices/virtio_blk/rw_backend.c" -o "$build/test"
"$build/test"
