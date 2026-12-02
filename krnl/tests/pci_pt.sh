#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -g -O1 -fno-pie -no-pie \
 -ffunction-sections -fdata-sections -Wl,--gc-sections -fsanitize=address,undefined \
 "$here/pci_pt.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
