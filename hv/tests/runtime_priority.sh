#!/bin/sh
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
# The legacy runtime is still a translation-unit fragment. Exercise the exact
# production entry gate with host I/O mocks until it becomes a normal module.
python3 - "$here/../firmware_windows_irq.inc" "$build/runtime_priority.inc" <<'PY'
import pathlib, re, sys
source = pathlib.Path(sys.argv[1]).read_text()
functions = []
for name in ('win_tpr_readback', 'win_nmi_before', 'win_irq_before'):
    match = re.search(r'^static (?:void|bool) ' + name + r'\([^\n]*\)\{\n.*?^\}', source, re.M | re.S)
    if not match:
        raise SystemExit('missing production function: ' + name)
    functions.append(match.group())
pathlib.Path(sys.argv[2]).write_text('\n'.join(functions) + '\n')
PY
python3 "$syle_test_root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
    -fno-sanitize-recover=undefined -I"$build" \
    "$here/runtime_priority.c" "$here/../../hvpp/vm/vcpu/events.cpp" "$here/../../hvpp/vm/vcpu/guest_apic.c" \
    "$here/../lapic.c" "$here/../lapic_timer.c" -o "$build/test"
"$build/test"
