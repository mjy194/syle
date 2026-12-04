#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$here/../firmware_windows_irq.inc" "$tmp/route_impl.h" <<'PY'
import sys
from pathlib import Path
s=Path(sys.argv[1]).read_text()
Path(sys.argv[2]).write_text(s[s.index('static bool win_io_enqueue'):s.index('static void win_irq_reset')])
PY
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -I"$tmp" "$here/ioapic_context.c" "$here/../../hvpp/vm/devices/ioapic.cpp" "$here/../../hvpp/vm/vcpu/guest_apic.c" "$here/../lapic.c" "$here/../lapic_timer.c" -o "$tmp/test"
"$tmp/test"
