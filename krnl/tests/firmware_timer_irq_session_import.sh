#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 "$here/../../hv/firmware_timer_100m.c" "$here/../../hv/linux_external_irq.c" \
 "$here/../../hv/firmware_timer_irq_owner.c" "$here/../../hv/firmware_timer_irq_import.c" \
 "$here/../../hv/firmware_timer_irq_route.c" "$here/../../hv/firmware_timer_irq_session.c" \
 "$here/../../hv/firmware_timer_irq_session_import.c" "$here/firmware_timer_irq_session_import.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -ffreestanding -fno-builtin \
 -c "$here/../../hv/firmware_timer_irq_session_import.c" -o "$tmp/model.o"
