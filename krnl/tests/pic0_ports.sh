#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 tools/host_cc.py -std=c11 -Ikrnl -Ihv -Wall -Wextra -Werror -fsanitize=address,undefined -g krnl/host-tests/pic0_ports.c hv/pic0_ports.c hv/pic0.c hvpp/vm/devices/pic/masked.c hvpp/vm/devices/pio_adapters.cpp hvpp/vm/devices/legacy_isa.c hvpp/vm/devices/pit/channel2.c hvpp/vm/devices/pit/channel0.c hvpp/vm/devices/pic/master.c hvpp/vm/devices/uart/runtime.c hvpp/vm/devices/uart/model.c -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
python3 tools/host_cc.py -std=c11 -Ikrnl -Ihv -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only -mno-red-zone -c hv/pic0_ports.c -o "$tmp/model.o"
