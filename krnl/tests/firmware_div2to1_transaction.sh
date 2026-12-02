#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -DSYLE_EXPERIMENTAL_DIV2_TO_1 -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 "$here/../../hv/firmware_layout.c" "$here/../../hv/firmware_memory.c" "$here/../../hv/firmware_mmio_memory.c" "$here/../../hv/guest_mmio_mov.c" "$here/../../hv/firmware_clock_apic_transaction.c" "$here/../../hv/firmware_apic_guard.c" "$here/../../hv/firmware_timer_100m.c" "$here/../../hv/firmware_timer_100m_mmio.c" "$here/../../hv/guest_apic.c" "$here/../../hv/lapic.c" "$here/../../hv/lapic_timer.c" "$here/../../hv/firmware_timer_div2to1.c" "$here/firmware_div2to1_transaction.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CC:-cc} -DSYLE_EXPERIMENTAL_DIV2_TO_1 -std=c11 -Wall -Wextra -Werror -ffreestanding -fno-builtin \
 -c "$here/../../hv/firmware_clock_apic_transaction.c" -o "$tmp/memory.o"
