#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$root/hv/firmware_managed.inc" "$tmp/selected.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text();a=s.index('static bool fmg_vmcs_selected(');b=s.index('\n}',a)+2
Path(sys.argv[2]).write_text(s[a:b])
PY
for config in serial parallel; do
 flags=''
 if [ "$config" = parallel ]; then flags='-DSYLE_M2_HOST_PARALLEL'; fi
 ${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined $flags -I"$tmp" \
 "$root/hv/tests/diagnostic_vmcs.c" -o "$tmp/test"
 "$tmp/test"
done
