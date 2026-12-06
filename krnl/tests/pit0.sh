#!/bin/sh
# Pure mode-2/mode-4 gate-high model; no VM execution or runtime integration.
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 tools/host_cc.py -std=c11 -Ikrnl -Ihv -Wall -Wextra -Werror -fsanitize=address,undefined -g krnl/host-tests/pit0.c hvpp/vm/devices/pit/channel0.cpp -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -ffreestanding -fno-exceptions -fno-rtti -mgeneral-regs-only -mno-red-zone -c hvpp/vm/devices/pit/channel0.cpp -o "$tmp/pit0.o"
