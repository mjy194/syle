#!/bin/sh
set -eu
syle_resource_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$syle_resource_root/tools/host_cc.py" -std=c11 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 "$here/../../hvpp/vm/vmem/firmware_layout.cpp" "$here/../../hvpp/mach/firmware_memory.cpp" "$here/../../hv/mach_profile.c" "$here/../../hvpp/mach/mach_mem.cpp" "$here/../../hvpp/vm/vmem/firmware_ram_access.cpp" "$here/../../hvpp/hv/host/page_resources.cpp" "$here/../../hvpp/hv/vmx/ept.cpp" "$here/../../hvpp/vm/vmem/firmware_mmio_memory.cpp" "$here/../../hvpp/vm/vmem/mmio_memory.cpp" "$here/../../hvpp/vm/devices/firmware_fwcfg_target.cpp" "$here/../../hvpp/vm/devices/firmware_fwcfg_transaction.cpp" "$here/../../hvpp/vm/devices/firmware_fwcfg.cpp" "$here/../../hvpp/vm/devices/acpi_tables.cpp" "$here/firmware_ramfb_transaction.c" "$here/../../hvpp/vm/devices/firmware_ramfb.cpp" "$here/../../hvpp/vm/devices/ramfb_config.cpp" -DFFC_RAMFB -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -ffreestanding -fno-builtin \
 -DFFC_RAMFB -c "$here/../../hvpp/vm/devices/firmware_fwcfg_transaction.cpp" -o "$tmp/memory.o"
