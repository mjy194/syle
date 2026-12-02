#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../firmware_disk_observe.inc" "$build/adapter.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
a=s.index('static bool disk_cpu_pit2_io(');b=s.index('static bool disk_pit2_io(',a)
Path(sys.argv[2]).write_text(s[a:b])
PY
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined -I"$build" "$here/pit2_owner.c" \
 "$here/../devices/pit/channel2.c" "$here/../vcpu/pit2_io.c" -o "$build/test"
"$build/test"
