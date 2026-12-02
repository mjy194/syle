#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
src='hv/platform/legacy_isa.c hv/vcpu/legacy_io.c hv/devices/pit/channel0.c hv/devices/pic/master.c hv/devices/pic/masked.c hv/devices/uart/runtime.c hv/devices/uart/model.c'
${CC:-cc} -std=c11 -Ikrnl -Ihv -Wall -Wextra -Werror -fsanitize=address,undefined -g krnl/host-tests/linux_pic04_uart_clock.c $src -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CC:-cc} -std=c11 -Ikrnl -Ihv -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only -mno-red-zone -c hv/platform/legacy_isa.c -o "$tmp/domain.o"
