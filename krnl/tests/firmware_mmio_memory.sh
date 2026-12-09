#!/bin/sh
set -eu
syle_resource_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$syle_resource_root/tools/host_cc.py" -std=c11 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 "$here/../../hvpp/vm/vmem/firmware_layout.cpp" "$here/../../hvpp/mach/firmware_memory.cpp" "$here/../../hv/mach_profile.c" "$here/../../hvpp/mach/mach_mem.cpp" "$here/../../hvpp/vm/vmem/firmware_ram_access.cpp" "$here/../../hvpp/hv/host/page_resources.cpp" "$here/../../hvpp/hv/vmx/ept.cpp" "$here/../../hvpp/vm/vmem/firmware_mmio_memory.cpp" "$here/../../hvpp/vm/vmem/mmio_memory.cpp" "$here/../../hvpp/vm/vmem/guest_mmio_mov.cpp" "$here/firmware_mmio_memory.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -ffreestanding -fno-builtin \
 -c "$here/../../hvpp/vm/vmem/firmware_mmio_memory.cpp" -o "$tmp/memory.o"
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -ffreestanding -fno-builtin -fno-exceptions -fno-rtti \
 -c "$here/../../hvpp/vm/vmem/mmio_memory.cpp" -o "$tmp/memory-core.o"

for ram_flags in "" "-DSYLE_WINDOWS_RAM_4G"; do
python3 "$syle_resource_root/tools/host_cc.py" $ram_flags -DSYLE_WINDOWS_GUEST -DSYLE_FIRMWARE_BOOT_LINUX -I"$here/.." -std=c11 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -Wno-missing-field-initializers -O2 -fsanitize=undefined -fno-sanitize-recover=undefined \
 "$here/../../hvpp/vm/vmem/firmware_layout.cpp" "$here/../../hvpp/mach/firmware_memory.cpp" "$here/../../hv/mach_profile.c" "$here/../../hvpp/mach/mach_mem.cpp" "$here/../../hvpp/vm/vmem/firmware_ram_access.cpp" "$here/../../hvpp/hv/host/page_resources.cpp" "$here/../../hvpp/hv/vmx/ept.cpp" "$here/../../hvpp/vm/vmem/firmware_mmio_memory.cpp" "$here/../../hvpp/vm/vmem/mmio_memory.cpp" "$here/../../hvpp/vm/vmem/guest_mmio_mov.cpp" "$here/firmware_mmio_memory.c" -o "$tmp/windows"
"$tmp/windows"
done
