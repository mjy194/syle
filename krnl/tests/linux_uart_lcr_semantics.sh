#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d /tmp/syle-lcr.XXXXXX)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for test in host-tests/linux_uart_lcr_semantics tests/linux_uart tests/linux_uart_model_io tests/linux_uart_runtime; do
 python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g "krnl/$test.c" hvpp/vm/devices/uart/model.c hvpp/vm/devices/pio_adapters.cpp hvpp/vm/devices/uart/runtime.c  hvpp/vm/devices/legacy_isa.c hvpp/vm/devices/pit/channel2.c hvpp/vm/devices/pit/channel0.c hvpp/vm/devices/pic/master.c hvpp/vm/devices/pic/masked.c -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
cc -std=c11 -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only -mno-red-zone -c hvpp/vm/devices/uart/model.c -o "$tmp/uart.o"
