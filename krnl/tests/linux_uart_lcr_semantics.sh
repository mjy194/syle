#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d /tmp/syle-lcr.XXXXXX)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for test in host-tests/linux_uart_lcr_semantics tests/linux_uart tests/linux_uart_model_io tests/linux_uart_runtime; do
 python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g "krnl/$test.c" hv/devices/uart/model.c hvpp/vm/devices/pio_adapters.cpp hv/devices/uart/runtime.c  hv/platform/legacy_isa.c hv/devices/pit/channel2.c hv/devices/pit/channel0.c hv/devices/pic/master.c hv/devices/pic/masked.c -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
cc -std=c11 -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only -mno-red-zone -c hv/devices/uart/model.c -o "$tmp/uart.o"
