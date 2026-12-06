#!/bin/sh
# Pure host model only; no runtime integration or VM.
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -Ikrnl -Ihv hvpp/vm/devices/pic/master.cpp krnl/host-tests/pic_master_04.c -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -ffreestanding -fno-exceptions -fno-rtti -Ikrnl -Ihv -c hvpp/vm/devices/pic/master.cpp -o "$tmp/model.o"
