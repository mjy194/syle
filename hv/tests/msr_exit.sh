#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$here/../runtime/firmware.c" "$tmp/msr_exit.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
a=s[s.index('static inline bool firmware_instruction_admit'):s.index('static struct syle_bsp_exit_ops firmware_bsp_ops')]
b=s[s.index('struct firmware_bsp_msr_ctx {'):s.index('static bool firmware_cr_exit')]
Path(sys.argv[2]).write_text(a+b)
t=(Path(sys.argv[1]).parent.parent/'firmware_tsc_read.h').read_text()
Path(sys.argv[2]).with_name('tsc_handles.inc').write_text(t[t.index('static inline bool ftsc_handles'):t.index('struct ftsc_sample')])
PY
for flags in "" "-DSYLE_NESTED_VMX"; do
 cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined $flags -I"$tmp" -c "$here/msr_exit.c" -o "$tmp/msr_exit.o"
 c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined "$here/../../hvpp/vm/vcpu/instructions.cpp" "$tmp/msr_exit.o" -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
