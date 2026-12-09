#!/bin/sh
set -eu
syle_resource_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$syle_resource_root/tools/host_cc.py" -std=c11 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -pedantic -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer firmware_pci_bus.c pci_config_projection.c firmware_ram_adapter.c firmware_bus_disk_test.c backend.c transport.c ../../hvpp/mach/firmware_memory.cpp ../../hv/mach_profile.c ../../hvpp/mach/mach_mem.cpp ../../hvpp/vm/vmem/firmware_ram_access.cpp ../../hvpp/hv/host/page_resources.cpp ../../hvpp/hv/vmx/ept.cpp ../../hvpp/vm/vmem/firmware_layout.cpp ../../hvpp/vm/devices/firmware_pci_probe.cpp ../../hvpp/vm/devices/firmware_piix_pm.cpp ../../hvpp/vm/devices/firmware_pmtimer.cpp ../../hvpp/vm/devices/firmware_cpuhp_absent.cpp ../../hvpp/vm/devices/firmware_port92.cpp -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"

python3 "$syle_resource_root/tools/host_cc.py" -DBUS_INIT=vfb_init_projected -std=c11 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -pedantic -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer firmware_pci_bus.c pci_config_projection.c firmware_ram_adapter.c firmware_bus_disk_test.c backend.c transport.c ../../hvpp/mach/firmware_memory.cpp ../../hv/mach_profile.c ../../hvpp/mach/mach_mem.cpp ../../hvpp/vm/vmem/firmware_ram_access.cpp ../../hvpp/hv/host/page_resources.cpp ../../hvpp/hv/vmx/ept.cpp ../../hvpp/vm/vmem/firmware_layout.cpp ../../hvpp/vm/devices/firmware_pci_probe.cpp ../../hvpp/vm/devices/firmware_piix_pm.cpp ../../hvpp/vm/devices/firmware_pmtimer.cpp ../../hvpp/vm/devices/firmware_cpuhp_absent.cpp ../../hvpp/vm/devices/firmware_port92.cpp -o "$tmp/projected"
ASAN_OPTIONS=detect_leaks=0 "$tmp/projected"
