#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -O1 -g \
 -fsanitize=address,undefined "$here/pci_pt_string.c" "$here/../../hvpp/vm/devices/pci_pt_access.cpp" \
 "$here/../../hvpp/vm/vmem/guest_mmio_mov.cpp" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
