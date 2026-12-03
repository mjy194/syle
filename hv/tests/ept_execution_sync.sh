#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$root" "$tmp/ept_execution_callbacks.inc" <<'PY'
from pathlib import Path
import sys
root=Path(sys.argv[1]);parallel=(root/'hv/firmware_host_parallel.inc').read_text()
managed=(root/'hv/firmware_managed.inc').read_text()
shootdown=parallel[parallel.index('static bool fmp_shared_invept(void){'):parallel.index('static enum lvs_result fmp_run_remote(void){')]
control=managed[managed.index('static bool fmg_memory_quiescent('):managed.index('static bool fmg_memory_detached(')]
Path(sys.argv[2]).write_text(shootdown+control)
PY
${CC:-cc} -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
 -I"$tmp" "$root/hv/tests/ept_execution_sync.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
