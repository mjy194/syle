#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -I"$here/.." -I"$here/../../hv" -std=c11 -Wall -Wextra -Werror -Wno-unused-function -O1 -g \
 -fsanitize=address,undefined "$here/pci_pt_string.c" "$here/../../hv/guest_mmio_mov.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
