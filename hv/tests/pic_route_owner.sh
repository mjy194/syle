#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../runtime/firmware.c" "$build/adapter.inc" <<'PY'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text();a=s.index('static bool disk_pic_route(');b=s.index('/* REP OUTSB',a)
Path(sys.argv[2]).write_text(s[a:b])
PY
for flags in "" "-DSYLE_WINDOWS_GUEST"; do
python3 "$here/../../tools/host_cc.py" $flags -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined -I"$build" -I"$here/../../hvpp" "$here/pic_route_owner.c" "$here/../../hvpp/vm/vcpu/state.cpp" "$here/../../hvpp/hv/hvcpu.cpp" "$here/../../hvpp/boot/legacy_disk_runtime.cpp" -o "$build/test"
"$build/test"
done
