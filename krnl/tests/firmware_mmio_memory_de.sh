#!/bin/sh
set -eu
syle_resource_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for profile in default de; do
 flags=""; if [ "$profile" = de ]; then flags=-DSYLE_FMM_DE_CONFIG; fi
 python3 "$syle_resource_root/tools/host_cc.py" -std=c11 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined $flags \
 "$here/../../hvpp/vm/vmem/firmware_layout.cpp" "$here/../../hvpp/mach/firmware_memory.cpp" "$here/../../hv/mach_profile.c" "$here/../../hvpp/mach/mach_mem.cpp" "$here/../../hvpp/vm/vmem/firmware_ram_access.cpp" "$here/../../hvpp/hv/host/page_resources.cpp" "$here/../../hvpp/hv/vmx/ept.cpp" "$here/../../hvpp/vm/vmem/firmware_mmio_memory.cpp" "$here/../../hvpp/vm/vmem/mmio_memory.cpp" "$here/firmware_mmio_memory_de.c" -o "$tmp/$profile"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/$profile"
done
