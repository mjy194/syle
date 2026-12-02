#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../../krnl/kernel_debugger.c" "$build/stop.inc" <<'PY'
from pathlib import Path
import sys
source=Path(sys.argv[1]).read_text()
Path(sys.argv[2]).write_text(source[source.index('void host_debug_stop('):])
PY
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -I"$build" "$here/host_debug.c" -o "$build/test"
"$build/test"
