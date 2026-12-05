#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../runtime/firmware.c" "$build/nested_lapic_runtime.inc" <<'PY'
import pathlib, re, sys
source = pathlib.Path(sys.argv[1]).read_text()
functions = []
for name in ('nested_win_l2_interrupt', 'nested_win_l2_stage'):
    match = re.search(r'^static (?:int|bool) ' + name + r'\([^;]*?\{.*?^\}', source, re.M | re.S)
    if not match:
        raise SystemExit('missing production function: ' + name)
    functions.append(match.group())
pathlib.Path(sys.argv[2]).write_text('\n'.join(functions) + '\n')
PY
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
    -fno-sanitize-recover=undefined -I"$build" "$here/nested_lapic_transfer.c" \
    "$here/../../hvpp/vm/vcpu/lapic_transfer.c" "$here/../../hvpp/vm/vcpu/guest_apic.c" \
    "$here/../lapic.c" "$here/../lapic_timer.c" -o "$build/test"
"$build/test"
