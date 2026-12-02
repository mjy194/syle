#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d);trap 'rm -rf "$tmp"' EXIT HUP INT TERM
api=${SESSION_API_DIR:-hv}
${CC:-cc} -std=c11 -Wall -Wextra -Werror -Ikrnl -Ihv -I"$api" -fsanitize=address,undefined -g krnl/host-tests/linux_nonpresent_pf.c hv/linux_nonpresent_pf.c hv/linux_mmio_memory.c -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -Ikrnl -Ihv -I"$api" -ffreestanding -mgeneral-regs-only -mno-red-zone -c hv/linux_nonpresent_pf.c -o "$tmp/native.o"
