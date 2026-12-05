#!/bin/sh
set -eu
syle_resource_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for flags in "" "-DFFC_NO_KERNEL_BLOBS"; do
python3 "$syle_resource_root/tools/host_cc.py" $flags -std=c11 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 "$here/../../hv/firmware_layout.c" "$here/../../hv/firmware_memory.c" "$here/../../hvpp/mach/mach_mem.cpp" "$here/../../hvpp/hv/page_resources.cpp" "$here/../../hvpp/hv/vmx/ept.cpp" "$here/../../hv/firmware_mmio_memory.c" "$here/../../hvpp/vm/vmem/mmio_memory.cpp" "$here/../../hv/firmware_fwcfg_target.c" "$here/../../hv/firmware_fwcfg_transaction.c" "$here/../../hvpp/vm/devices/firmware_fwcfg.cpp" "$here/firmware_fwcfg_no_blobs_transaction.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
${CC:-cc} -std=c11 -Wall -Wextra -Werror -ffreestanding -fno-builtin \
 -c "$here/../../hv/firmware_fwcfg_transaction.c" -o "$tmp/memory.o"
