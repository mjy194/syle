#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/.." "$build" <<'PY'
from pathlib import Path
import sys
root,out=map(Path,sys.argv[1:])
s=(root/'firmware_hpet.inc').read_text()
a=s.index('static bool firmware_hpet_commit_write(');b=s.index('static bool firmware_hpet_mmio(',a)
(out/'native.inc').write_text(s[a:b])
s=(root.resolve().parent/'hvpp/hv/vmx/nested/vmx_nested_entry.inc').read_text()
a=s.index('struct nested_hpet_instruction {');b=s.index('static bool nested_device_access(',a)
(out/'nested.inc').write_text(s[a:b])
s=(root/'runtime/firmware.c').read_text()
a=s.index('static bool vcpu_reg_write(');b=s.index('\n',a)
(out/'register.inc').write_text(s[a:b])
PY
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
    -fno-sanitize-recover=undefined -I"$build" "$here/hpet_commit.c" \
    "$here/../../hvpp/vm/devices/hpet.cpp" "$here/../../hvpp/vm/vcpu/state.cpp" "$here/../../hvpp/hv/hvcpu.cpp" -o "$build/test"
"$build/test"
