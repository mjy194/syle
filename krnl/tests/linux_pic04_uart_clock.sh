#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
src='hvpp/vm/devices/pit/channel2.cpp hvpp/vm/devices/legacy_isa.cpp hvpp/vm/devices/pio_adapters.cpp hvpp/vm/devices/pit/channel0.cpp hvpp/vm/devices/pic/master.cpp hvpp/vm/devices/pic/masked.cpp hvpp/vm/devices/uart/runtime.cpp hvpp/vm/devices/uart/model.cpp'
python3 tools/host_cc.py -std=c11 -Ikrnl -Ihv -Wall -Wextra -Werror -fsanitize=address,undefined -g krnl/host-tests/linux_pic04_uart_clock.c $src -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -Ikrnl -Ihv -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only -mno-red-zone -c hvpp/vm/devices/legacy_isa.cpp -o "$tmp/domain.o"
