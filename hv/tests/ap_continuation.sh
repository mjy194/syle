#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$here/../runtime/firmware.c" "$tmp/continuation.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
Path(sys.argv[2]).write_text(s[s.index('static bool ap_continue_call'):s.index('static bool firmware_ap_sample')])
PY
for flags in "" "-DSYLE_NESTED_VMX" "-DSYLE_WINDOWS_GUEST -DSYLE_HOST_PARALLEL" "-DSYLE_RUNTIME_SMP"; do
 python3 "$here/../../tools/host_cc.py" -std=c11 -ffunction-sections -Wl,--gc-sections -Wall -Wextra -Werror -fsanitize=address,undefined $flags -I"$tmp" "$here/ap_continuation.c" "$here/../mach_profile.c" "$here/../../hvpp/vm/ap_runtime.cpp" -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
