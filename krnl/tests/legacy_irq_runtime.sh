#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 tools/host_cc.py -std=c11 -Ikrnl -Ihv -Wall -Wextra -Werror -fsanitize=address,undefined -g krnl/host-tests/legacy_irq_runtime.c hv/legacy_irq_runtime.c hvpp/vm/devices/pit/channel0.cpp hv/pic0.c hv/pit0_transaction.c hv/pic0_glue.c hvpp/vm/external_irq.cpp hvpp/vm/guest_wait.cpp -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CC:-cc} -std=c11 -Ikrnl -Ihv -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only -mno-red-zone -c hv/legacy_irq_runtime.c -o "$tmp/model.o"
