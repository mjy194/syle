#!/bin/sh
set -eu
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cc -std=c11 -Wall -Wextra -Werror -pedantic -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer firmware_pci_bus.c pci_config_projection.c firmware_ram_adapter.c firmware_bus_disk_test.c backend.c transport.c ../../hv/firmware_memory.c ../../hv/firmware_layout.c ../../hv/firmware_pci_probe.c ../../hv/firmware_piix_pm.c ../../hv/firmware_pmtimer.c ../../hv/firmware_cpuhp_absent.c ../../hv/firmware_port92.c -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"

cc -DBUS_INIT=vfb_init_projected -std=c11 -Wall -Wextra -Werror -pedantic -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer firmware_pci_bus.c pci_config_projection.c firmware_ram_adapter.c firmware_bus_disk_test.c backend.c transport.c ../../hv/firmware_memory.c ../../hv/firmware_layout.c ../../hv/firmware_pci_probe.c ../../hv/firmware_piix_pm.c ../../hv/firmware_pmtimer.c ../../hv/firmware_cpuhp_absent.c ../../hv/firmware_port92.c -o "$tmp/projected"
ASAN_OPTIONS=detect_leaks=0 "$tmp/projected"
