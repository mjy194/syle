#!/bin/sh
# Host bridge only; no runtime integration or VM.
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -Ikrnl -Ihv hv/pic_master_04_glue.c hvpp/vm/devices/pic/master.cpp hv/linux_external_irq.c krnl/host-tests/pic_master_04_glue.c -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -ffreestanding -Ikrnl -Ihv -c hv/pic_master_04_glue.c -o "$tmp/model.o"
