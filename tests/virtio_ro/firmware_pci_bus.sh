#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 ../../tools/host_cc.py -std=c11 -Wall -Wextra -Werror -pedantic -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer firmware_pci_bus.c pci_config_projection.c firmware_pci_bus_test.c backend.c transport.c ../../hvpp/vm/devices/firmware_pci_probe.cpp ../../hvpp/vm/devices/firmware_piix_pm.cpp ../../hvpp/vm/devices/platform_chipset.cpp -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
