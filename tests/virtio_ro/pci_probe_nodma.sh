#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 ../../tools/host_cc.py -std=c11 -Wall -Wextra -Werror -pedantic -O1 -g -fsanitize=address,undefined pci_probe_nodma.c pci_probe_nodma_test.c pci_config_projection.c firmware_pci_bus.c backend.c transport.c ../../hvpp/vm/devices/firmware_pci_probe.cpp ../../hvpp/vm/devices/firmware_piix_pm.cpp ../../hvpp/vm/devices/firmware_pmtimer.cpp ../../hvpp/vm/devices/firmware_cpuhp_absent.cpp ../../hvpp/vm/devices/firmware_port92.cpp -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
cc -std=c11 -O1 -ffreestanding -fno-builtin -mno-red-zone -mgeneral-regs-only -fno-stack-protector -fno-pic -fno-pie -c pci_probe_nodma.c -o "$tmp/probe.o"
objdump -dr "$tmp/probe.o" > "$tmp/probe.asm"
echo 'no-DMA probe kernel-ABI object compiled (not linked/booted)'
