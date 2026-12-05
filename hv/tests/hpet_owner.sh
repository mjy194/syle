#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../runtime/firmware.c" "$build" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text();out=Path(sys.argv[2])
a=s.index('static bool firmware_hpet_tick(struct firmware_vm *vm,uint64_t now){');b=s.index('\n#endif',a)
r=s.index('struct firmware_hpet_route {');e=s.index('static bool fw_hpet_ioapic_irq(',r)
(out/'tick.inc').write_text(s[r:e]+s[a:b])
a=s.rindex('static bool firmware_hpet_access(');b=s.index('static bool fw_hpet_wr(',a)
(out/'access.inc').write_text(s[a:b])
PY
for profile in base irq; do
    define=
    if [ "$profile" = irq ]; then define=-DSYLE_WINDOWS_GUEST; fi
    python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
        -fno-sanitize-recover=undefined $define -I"$build" "$here/hpet_owner.c" \
        "$here/../../hvpp/vm/devices/hpet.cpp" -o "$build/$profile"
    "$build/$profile"
done
