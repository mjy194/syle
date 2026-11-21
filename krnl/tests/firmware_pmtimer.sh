#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -I"$here/.." -g -fsanitize=address,undefined "$here/../firmware_pmtimer.c" "$here/firmware_pmtimer.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -ffreestanding -fno-builtin -c "$here/../firmware_pmtimer.c" -o "$tmp/model.o"
platform="$here/../../m2/platform/krnl"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -DSYLE_M2_WINDOWS -DSYLE_FPM_SCI_CONTROL -I"$platform" "$platform/firmware_pmtimer.c" "$here/firmware_pmtimer.c" -o "$tmp/windows"
"$tmp/windows"
