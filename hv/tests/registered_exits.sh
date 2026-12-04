#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$root/hv/runtime/firmware.c" "$tmp/registered.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
a=s[s.index('struct firmware_exit_frame {'):s.index('static bool firmware_tsc_exit(')]
b=s[s.index('#ifdef SYLE_GUEST_SMP\n#define SYLE_AP_ROUTE'):s.index('static bool dispatch(uint64_t reason){')]
c=s[s.index('static bool firmware_bsp_cpuid_query('):s.index('static bool firmware_exception_exit(')]
Path(sys.argv[2]).write_text(a+c+b)
PY
for flags in "" "-DSYLE_WINDOWS_GUEST" "-DSYLE_WINDOWS_GUEST -DSYLE_DEBUG_L1_PF"; do
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined $flags -I"$tmp" -c "$here/registered_exits.c" -o "$tmp/test.o"
c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined "$root/hvpp/vm/exit_dispatch.cpp" "$root/hvpp/vm/vcpu/instructions.cpp" "$tmp/test.o" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
