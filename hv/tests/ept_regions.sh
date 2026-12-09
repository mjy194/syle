#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$root/tools/host_cc.py" -std=c11 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 "$root/hvpp/tests/ept_regions.cpp" "$root/hvpp/hv/vmx/ept.cpp" "$root/hvpp/hv/vmx/vmx_backend.cpp" \
 "$root/hvpp/vm/vmem/vmem.cpp" "$root/hvpp/vm/vmem/vmem_regions.cpp" "$root/hvpp/hv/hvmem.cpp" \
 "$root/hvpp/hv/host/page_resources.cpp" "$root/hvpp/mach/firmware_memory.cpp" "$root/hv/mach_profile.c" "$root/hvpp/mach/mach_mem.cpp" "$root/hvpp/vm/vmem/firmware_ram_access.cpp" "$root/hvpp/vm/vmem/firmware_layout.cpp" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
