#!/bin/sh
set -eu
syle_resource_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$syle_resource_root/tools/host_cc.py" -std=c11 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -DSYLE_FMM_DE_CONFIG \
 "$here/../../hvpp/vm/vmem/firmware_layout.cpp" "$here/../../hvpp/mach/firmware_memory.cpp" "$here/../../hv/mach_profile.c" "$here/../../hvpp/mach/mach_mem.cpp" "$here/../../hvpp/vm/vmem/firmware_ram_access.cpp" "$here/../../hvpp/hv/host/page_resources.cpp" "$here/../../hvpp/hv/vmx/ept.cpp" "$here/../../hvpp/vm/vmem/firmware_mmio_memory.cpp" "$here/../../hvpp/vm/vmem/mmio_memory.cpp" \
 "$here/../../hvpp/vm/vcpu/firmware_pause.cpp" "$here/firmware_pause.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -ffreestanding -fno-builtin \
 -c "$here/../../hvpp/vm/vcpu/firmware_pause.cpp" -o "$tmp/pause.o"

platform="$here/../../hv"
# Exercise the extended configuration of the shared page walker.
python3 "$syle_resource_root/tools/host_cc.py" -std=c11 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -O2 -D_POSIX_C_SOURCE=200112L -DSYLE_WINDOWS_GUEST \
 -DSYLE_FIRMWARE_BOOT_LINUX -DSYLE_FMM_DE_CONFIG -I"$here/.." \
 "$here/../../hvpp/vm/vmem/firmware_layout.cpp" \
 "$here/../../hvpp/mach/firmware_memory.cpp" "$here/../../hv/mach_profile.c" "$here/../../hvpp/mach/mach_mem.cpp" "$here/../../hvpp/vm/vmem/firmware_ram_access.cpp" "$here/../../hvpp/hv/host/page_resources.cpp" "$here/../../hvpp/hv/vmx/ept.cpp" "$here/../../hvpp/vm/vmem/firmware_mmio_memory.cpp" "$here/../../hvpp/vm/vmem/mmio_memory.cpp" \
 "$here/../../hvpp/vm/vcpu/firmware_pause.cpp" "$here/firmware_pause.c" -o "$tmp/windows"
"$tmp/windows"
python3 "$syle_resource_root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 "$here/../../hvpp/vm/vcpu/firmware_pause.cpp" "$platform/tests/pause_commit.c" -o "$tmp/commit"
"$tmp/commit"
