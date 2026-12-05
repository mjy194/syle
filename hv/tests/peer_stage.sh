#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$here/../runtime/firmware.c" "$tmp/peer_stage.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
Path(sys.argv[2]).write_text(s[s.index('#ifdef SYLE_RUNTIME_PARALLEL\nstatic bool fmg_run_runtime_group'):s.index('static uint64_t fmg_exit_reason(')])
PY
for flags in "" "-DSYLE_HOST_PARALLEL" "-DSYLE_HOST_PARALLEL -DSYLE_WINDOWS_GUEST" "-DSYLE_HOST_PARALLEL -DSYLE_RUNTIME_PARALLEL"; do
 python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -DSYLE_GUEST_SMP $flags -I"$tmp" "$here/peer_stage.c" "$here/../../hvpp/vm/uefi_round_driver.cpp" -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
