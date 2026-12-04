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
a=s.index('static bool firmware_inject_gp(')
b=s.index('\n#endif',a)
Path(sys.argv[2]).write_text(s[a:b])
PY
python3 "$syle_test_root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined -I"$build" "$here/gp_admission.c" \
 "$here/../../hvpp/vm/vcpu/events.cpp" "$here/../../hvpp/vm/vcpu/guest_apic.c" "$here/../lapic.c" "$here/../lapic_timer.c" -o "$build/test"
"$build/test"
