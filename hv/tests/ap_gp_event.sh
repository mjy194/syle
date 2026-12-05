#!/bin/sh
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../runtime/firmware.c" "$build/adapter.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
a=s.index('static bool firmware_ap_msr_gp(')
b=s.index('/* Read exit-only fields',a)
c=s.index('static bool firmware_ap_prepare_entry(')
d=s.index(' unsigned shift=20;',c)
Path(sys.argv[2]).write_text(s[a:b]+s[c:d]+' return true;\n}\n')
PY
for flags in "" "-DSYLE_DEBUG_L1_PF"; do
python3 "$syle_test_root/tools/host_cc.py" $flags -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined -I"$build" "$here/ap_gp_event.c" \
 "$here/../../hvpp/vm/vcpu/events.cpp" "$here/../../hvpp/vm/vcpu/guest_apic.cpp" "$here/../../hvpp/vm/vcpu/lapic.cpp" "$here/../../hvpp/vm/vcpu/lapic_timer.cpp"  "$here/../../hvpp/vm/vcpu/state.cpp" "$here/../../hvpp/hv/hvcpu.cpp" -o "$build/test"
"$build/test"
done
