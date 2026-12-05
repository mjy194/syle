#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$root" "$tmp/ept_execution_callbacks.inc" <<'PY'
from pathlib import Path
import sys
root=Path(sys.argv[1])
managed=(root/'hv/firmware_managed.inc').read_text()
control=managed[managed.index('static bool fmg_memory_quiescent('):managed.index('static bool fmg_memory_detached(')]
Path(sys.argv[2]).write_text(control)
PY
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
 -I"$tmp" "$root/hv/tests/ept_execution_sync.c" "$root/hvpp/boot/host_parallel.cpp" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
