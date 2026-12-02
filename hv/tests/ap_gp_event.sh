#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../firmware_ap_start.inc" "$build/adapter.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
a=s.index('static bool firmware_ap_msr_gp(')
b=s.index('/* Read exit-only fields',a)
c=s.index('static bool firmware_ap_prepare_entry(')
d=s.index(' unsigned shift=20;',c)
Path(sys.argv[2]).write_text(s[a:b]+s[c:d]+' return true;\n}\n')
PY
for flags in "" "-DSYLE_DEBUG_L1_PF"; do
${CC:-cc} $flags -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined -I"$build" "$here/ap_gp_event.c" \
 "$here/../vcpu/gp_event.c" "$here/../vcpu/debug_pf.c" -o "$build/test"
"$build/test"
done
