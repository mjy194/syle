#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for test in host-tests/linux_uart_lcr_semantics tests/linux_uart tests/linux_uart_model_io tests/linux_uart_runtime; do
 python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -g "krnl/$test.c" hvpp/vm/devices/uart/model.cpp hvpp/vm/devices/pio_adapters.cpp hvpp/vm/devices/uart/runtime.cpp  hvpp/vm/devices/legacy_isa.cpp hvpp/vm/devices/pit/channel2.cpp hvpp/vm/devices/pit/channel0.cpp hvpp/vm/devices/pic/master.cpp hvpp/vm/devices/pic/masked.cpp -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -ffreestanding -fno-exceptions -fno-rtti -mgeneral-regs-only -mno-red-zone -c hvpp/vm/devices/uart/model.cpp -o "$tmp/uart.o"
