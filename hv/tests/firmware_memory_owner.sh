#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$here/../firmware_managed.inc" "$tmp/managed_memory.inc" <<'PY'
from pathlib import Path
import sys
source = Path(sys.argv[1]).read_text()
prepare = source[source.index('static bool fmg_clock_sample_ns('):source.index('static int fmg_release(void *ctx);')]
release = source[source.index('static int fmg_release(void*ctx){'):source.index('static int fmg_send(void*ctx,')]
Path(sys.argv[2]).write_text(prepare + release)
PY
${CC:-cc} -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 -DSYLE_M2_WINDOWS -DSYLE_M2_HOST_PARALLEL -DSYLE_FIRMWARE_PERSISTENT \
 -I"$tmp" "$here/firmware_memory_owner.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
