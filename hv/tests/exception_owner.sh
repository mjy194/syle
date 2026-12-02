#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../runtime/firmware_exception.inc" "$build/adapter.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
a=s.index('static bool firmware_exception_pending(')
b=s.index('#if defined(SYLE_M2_WINDOWS) || defined(SYLE_M2_NESTED)',a)
c=s.index('static bool firmware_exception_entry(')
Path(sys.argv[2]).write_text(s[a:b]+s[c:])
PY
for flags in "" "-DSYLE_M2_WINDOWS" "-DSYLE_M2_WINDOWS -DSYLE_DEBUG_L1_PF"; do
${CC:-cc} -std=c11 -Wall -Wextra -Werror $flags -fsanitize=undefined \
 -fno-sanitize-recover=undefined -I"$build" "$here/exception_owner.c" \
 "$here/../vcpu/gp_event.c" "$here/../vcpu/debug_pf.c" -o "$build/test"
"$build/test"
done
