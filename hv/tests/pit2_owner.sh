#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../runtime/firmware.c" "$build/adapter.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
a=s.index('static bool disk_cpu_pit2_io(');b=s.index('static bool disk_pit2_io(',a)
Path(sys.argv[2]).write_text(s[a:b])
PY
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined -I"$build" -I"$here/../../hvpp" "$here/pit2_owner.c" \
 "$here/../../hvpp/vm/devices/pit/channel2.c" "$here/../../hvpp/vm/devices/pio_adapters.cpp" "$here/../../hvpp/vm/devices/legacy_isa.c" "$here/../../hvpp/vm/devices/pit/channel0.c" "$here/../../hvpp/vm/devices/pic/master.c" "$here/../../hvpp/vm/devices/pic/masked.c" "$here/../../hvpp/vm/devices/uart/runtime.c" "$here/../../hvpp/vm/devices/uart/model.c" "$here/../../hvpp/boot/legacy_disk_runtime.cpp" -o "$build/test"
"$build/test"
