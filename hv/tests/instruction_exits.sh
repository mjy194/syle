#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$here/../runtime/firmware.c" "$tmp/instruction_exits.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
a=s[s.index('static inline bool firmware_instruction_admit'):s.index('static bool firmware_tsc_exit')]
b=s[s.index('static bool firmware_exception_exit'):s.index('static bool firmware_wbinvd_exit')]
Path(sys.argv[2]).write_text(a+b)
PY
for flags in "" "-DSYLE_WINDOWS_GUEST" "-DSYLE_NESTED_VMX" "-DSYLE_WINDOWS_GUEST -DSYLE_NESTED_VMX"; do
 cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined $flags -I"$tmp" -c "$here/instruction_exits.c" -o "$tmp/test.o"
 c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined "$here/../../hvpp/vm/vcpu/ext/pmu.cpp" "$tmp/test.o" -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done

c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined "$here/../../hvpp/vm/vcpu/ext/pmu.cpp" "$here/pmu_retirement.cpp" -o "$tmp/pmu"
ASAN_OPTIONS=detect_leaks=0 "$tmp/pmu"
