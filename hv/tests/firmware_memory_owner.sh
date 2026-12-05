#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 - "$here/../runtime/firmware.c" "$tmp/managed_memory.inc" <<'PY'
from pathlib import Path
import sys
source = Path(sys.argv[1]).read_text()
prepare = source[source.index('static bool fmg_clock_sample_ns('):source.index('static int fmg_release(void *ctx);')]
release = source[source.index('static int fmg_release(void*ctx){'):source.index('static bool fmg_disk_ready(void *ctx)')]
cb = source[source.index('static bool fmg_uefi_release_all('):
            source.index('static void fmg_uefi_profile(')]
Path(sys.argv[2]).write_text(cb + prepare + release)
PY
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 -DSYLE_WINDOWS_GUEST -DSYLE_HOST_PARALLEL -DSYLE_FIRMWARE_PERSISTENT \
 -ffunction-sections -fdata-sections -Wl,--gc-sections -I"$tmp" "$here/firmware_memory_owner.c" "$here/../../hvpp/boot/managed_runtime.cpp" "$here/../../hvpp/boot/uefi_machine_control.cpp" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
