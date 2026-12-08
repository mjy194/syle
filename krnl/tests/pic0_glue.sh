#!/bin/sh
# Host-only component; not wired into runtime.
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 tools/host_cc.py -std=c11 -Ikrnl -Ihv -Wall -Wextra -Werror -fsanitize=address,undefined -g krnl/host-tests/pic0_glue.c hv/pic0_glue.c hv/pic0.c hvpp/vm/external_irq.cpp -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CC:-cc} -std=c11 -Ikrnl -Ihv -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only -mno-red-zone -c hv/pic0_glue.c -o "$tmp/model.o"
