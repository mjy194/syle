#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 pci_observer_shadow.py "$1" "$tmp/shadow.c"
python3 ../../tools/host_cc.py -std=c11 -Wall -Wextra -Werror -Wno-misleading-indentation -pedantic -O1 -g -fsanitize=address,undefined -I. "$tmp/shadow.c" pci_probe_nodma.c pci_config_projection.c firmware_pci_bus.c backend.c transport.c ../../hv/firmware_pci_probe.c ../../hvpp/vm/devices/firmware_piix_pm.cpp ../../hv/firmware_pmtimer.c ../../hv/firmware_cpuhp_absent.c ../../hv/firmware_port92.c -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
