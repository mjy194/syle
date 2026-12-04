#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$here/../firmware_ap_start.inc" "$tmp/ap_instruction_dispatch.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
Path(sys.argv[2]).write_text(s[s.index('static bool firmware_ap_route_prepare'):s.index('static bool linux_clock_read_exit')])
PY
for flags in "" "-DSYLE_WINDOWS_GUEST" "-DSYLE_NESTED_VMX" "-DSYLE_WINDOWS_GUEST -DSYLE_NESTED_VMX"; do
 cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined $flags -I"$tmp" -c "$here/ap_instruction_dispatch.c" -o "$tmp/test.o"
 c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined "$here/../../hvpp/vm/vcpu/instructions.cpp" "$tmp/test.o" -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
