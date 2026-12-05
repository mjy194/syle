#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined "$here/../../hv/firmware_timer_session.c" "$here/../../hv/firmware_timer_stage.c" "$here/../../hvpp/vm/vcpu/lapic_timer.cpp" "$here/firmware_timer_session.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -ffreestanding -fno-builtin -c "$here/../../hv/firmware_timer_session.c" -o "$tmp/session.o"
