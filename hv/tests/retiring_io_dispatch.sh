#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../runtime/firmware.c" "$build/adapter.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
a=s.index('static bool dispatch_retiring_io(')
b=s.index('\n#endif\nstruct firmware_exit_frame',a)
Path(sys.argv[2]).write_text(s[a:b])
PY
for flags in "" "-DSYLE_WINDOWS_GUEST"; do
${CC:-cc} -std=c11 -Wall -Wextra -Werror $flags \
 -fsanitize=undefined -fno-sanitize-recover=undefined -I"$build" \
 "$here/retiring_io_dispatch.c" -o "$build/test"
"$build/test"
done
