#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 "$here/../../hv/firmware_layout.c" "$here/../../hv/firmware_memory.c" "$here/firmware_memory.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -ffreestanding -fno-builtin \
 -c "$here/../../hv/firmware_memory.c" -o "$tmp/memory.o"
${CC:-cc} -DSYLE_M2_WINDOWS -std=c11 -Wall -Wextra -Werror -O2 \
 "$here/../../hv/firmware_layout.c" "$here/../../hv/firmware_memory.c" "$here/firmware_memory.c" -o "$tmp/windows-memory"
"$tmp/windows-memory"
