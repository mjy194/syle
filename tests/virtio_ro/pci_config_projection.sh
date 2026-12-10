#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 ../../tools/host_cc.py -std=c11 -Wall -Wextra -Werror -pedantic -O1 -g -fsanitize=address,undefined pci_config_projection.c pci_config_projection_test.c ../../hvpp/vm/devices/platform_chipset.cpp -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
