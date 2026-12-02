#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined "$here/../../hv/firmware_timer_session.c" "$here/../../hv/firmware_timer_stage.c" "$here/../../hv/lapic_timer.c" "$here/firmware_timer_session.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -ffreestanding -fno-builtin -c "$here/../../hv/firmware_timer_session.c" -o "$tmp/session.o"
