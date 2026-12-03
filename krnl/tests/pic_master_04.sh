#!/bin/sh
# Pure host model only; no runtime integration or VM.
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
${CC:-cc} -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -Ikrnl -Ihv hvpp/vm/devices/pic/master.c krnl/host-tests/pic_master_04.c -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -ffreestanding -Ikrnl -Ihv -c hvpp/vm/devices/pic/master.c -o "$tmp/model.o"
