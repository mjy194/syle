#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/.." "$build/adapter.inc" <<'PY'
from pathlib import Path
import sys
root=Path(sys.argv[1]);parts=[]
s=(root/'firmware_windows_irq.inc').read_text()
for first,last in [('static bool win_io_enqueue(', 'static void win_irq_reset('),
                   ('static bool firmware_irq_line(', '#include "../include/syle/host_i8042.h"')]:
    a=s.index(first);b=s.index(last,a);parts.append(s[a:b])
s=(root/'firmware_persistent_observe.inc').read_text()
a=s.index('static bool persistent_irq(struct firmware_vm *vm,bool level){')
b=s.index('\n#ifdef SYLE_BOOT_PERF',a);parts.append(s[a:b])
Path(sys.argv[2]).write_text('\n'.join(parts))
PY
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -DSYLE_WINDOWS_GUEST \
 -fsanitize=undefined -fno-sanitize-recover=undefined -I"$build" \
 "$here/disk_irq_owner.c" "$here/../../hvpp/vm/devices/ioapic.cpp" "$here/../../hvpp/vm/devices/pic/master.c" \
 "$here/../../hvpp/vm/vcpu/guest_apic.c" "$here/../lapic.c" "$here/../lapic_timer.c" -o "$build/test"
"$build/test"
