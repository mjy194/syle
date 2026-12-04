#!/bin/sh
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../runtime/firmware_exception.inc" "$build/adapter.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
a=s.index('static bool firmware_exception_pending(')
b=s.index('#if defined(SYLE_WINDOWS_GUEST) || defined(SYLE_NESTED_VMX)',a)
c=s.index('static bool firmware_exception_entry(')
Path(sys.argv[2]).write_text(s[a:b]+s[c:])
PY
for flags in "" "-DSYLE_WINDOWS_GUEST" "-DSYLE_WINDOWS_GUEST -DSYLE_DEBUG_L1_PF"; do
python3 "$syle_test_root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror $flags -fsanitize=undefined \
 -fno-sanitize-recover=undefined -I"$build" "$here/exception_owner.c" \
 "$here/../../hvpp/vm/vcpu/events.cpp" "$here/../../hvpp/vm/vcpu/guest_apic.c" "$here/../lapic.c" "$here/../lapic_timer.c"  -o "$build/test"
"$build/test"
done
