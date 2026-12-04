#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$here/../runtime/firmware.c" "$tmp/async_exits.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
a=s[s.index('static bool firmware_async_identity'):s.index('static enum vm_exit_action firmware_registered_exit')]
b=s[s.index('static enum lvs_result firmware_run_cpu'):s.index('#include "../core/firmware_host_pool.h"')]
Path(sys.argv[2]).write_text(a+b)
PY
for flags in "" "-DSYLE_FIRMWARE_PERSISTENT" "-DSYLE_WINDOWS_GUEST" "-DSYLE_WINDOWS_GUEST -DSYLE_FIRMWARE_PERSISTENT -DSYLE_TRACE_E1_CR8"; do
 cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined $flags -I"$tmp" "$here/async_exits.c" "$here/../guest_wait.c" -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
