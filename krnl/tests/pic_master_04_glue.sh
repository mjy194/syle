#!/bin/sh
# Host bridge only; no runtime integration or VM.
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -Ikrnl -Ihv -Ihvpp hvpp/vm/devices/pic/pic_master_04_glue.cpp hvpp/vm/devices/pic/master.cpp hvpp/vm/external_irq.cpp krnl/host-tests/pic_master_04_glue.c -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -ffreestanding -Ikrnl -Ihv -Ihvpp -c hvpp/vm/devices/pic/pic_master_04_glue.cpp -o "$tmp/model.o"
