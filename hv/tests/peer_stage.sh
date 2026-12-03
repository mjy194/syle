#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$here/../runtime/firmware.c" "$tmp/peer_stage.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
Path(sys.argv[2]).write_text(s[s.index('static enum vm_round_outcome fmg_complete_peers'):s.index('static enum vm_round_outcome fmg_dispatch_primary')])
PY
for flags in "" "-DSYLE_M2_HOST_PARALLEL" "-DSYLE_M2_HOST_PARALLEL -DSYLE_M2_WINDOWS" "-DSYLE_M2_HOST_PARALLEL -DSYLE_M2_RUNTIME_PARALLEL"; do
 cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined $flags -I"$tmp" "$here/peer_stage.c" -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
