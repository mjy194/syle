#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$build/adapter.inc" <<'PYCODE'
from pathlib import Path
import sys
s=Path('hv/firmware_disk_observe.inc').read_text()
a=s.index('static bool disk_tick(')
b=s.index('static bool disk_pic_route(',a)
Path(sys.argv[1]).write_text(s[a:b])
PYCODE
for flags in "" "-DSYLE_M2_WINDOWS"; do
python3 tools/host_cc.py $flags -I"$build" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined hv/tests/legacy_owner.c hv/platform/legacy_isa.c hvpp/vm/devices/pio_adapters.cpp hv/devices/pit/channel2.c \
 hv/devices/pit/channel0.c hv/devices/pic/master.c hv/devices/pic/masked.c hv/devices/uart/runtime.c \
 hv/devices/uart/model.c -o "$build/test"
"$build/test"
done
