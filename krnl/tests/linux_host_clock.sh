#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
b=$(mktemp -d); trap 'rm -rf "$b"' EXIT HUP INT TERM
python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -fsanitize=undefined,address ../hv/linux_host_clock.c tests/linux_host_clock.c -o "$b/test"
ASAN_OPTIONS=detect_leaks=0 "$b/test"
python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -ffreestanding -fno-stack-protector -c ../hv/linux_host_clock.c -o "$b/clock.o"
if nm -u "$b/clock.o" | grep -E '__.*ti3'; then echo 'unexpected 128-bit runtime' >&2; exit 1; fi
src='../hvpp/vm/devices/legacy_isa.cpp hvpp/vm/devices/pio_adapters.cpp ../hvpp/vm/devices/pit/channel0.cpp ../hvpp/vm/devices/pic/master.cpp ../hvpp/vm/devices/pic/masked.cpp  ../hvpp/vm/devices/uart/runtime.cpp  ../hvpp/vm/devices/pio_adapters.cpp ../hvpp/vm/devices/uart/model.cpp'
python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -fsanitize=undefined,address ../hv/linux_host_clock.c tests/linux_host_clock_domain.c $src -o "$b/domain"
ASAN_OPTIONS=detect_leaks=0 "$b/domain"
python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -fsanitize=undefined,address ../hv/linux_host_clock_source.c tests/linux_host_clock_source.c -o "$b/source"
ASAN_OPTIONS=detect_leaks=0 "$b/source"
python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -fsanitize=undefined,address ../hvpp/hv/host_clock_hv.cpp tests/linux_host_clock_hv.c -o "$b/hv"
ASAN_OPTIONS=detect_leaks=0 "$b/hv"
