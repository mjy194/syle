#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$build/adapter.inc" <<'PYCODE'
from pathlib import Path
import sys
s=Path('hv/runtime/firmware.c').read_text()
a=s.index('static bool disk_tick(struct firmware_vm *vm){')
b=s.index('static bool disk_pic_route(',a)
Path(sys.argv[1]).write_text(s[a:b])
PYCODE
for flags in "" "-DSYLE_WINDOWS_GUEST"; do
python3 tools/host_cc.py $flags -I"$build" -Ihvpp -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined hv/tests/legacy_owner.c hvpp/vm/devices/legacy_isa.c hvpp/vm/devices/pio_adapters.cpp hvpp/vm/devices/pit/channel2.c \
 hvpp/vm/devices/pit/channel0.c hvpp/vm/devices/pic/master.c hvpp/vm/devices/pic/masked.c hvpp/vm/devices/uart/runtime.c \
 hvpp/vm/devices/uart/model.c hvpp/boot/legacy_disk_runtime.cpp -o "$build/test"
"$build/test"
done
