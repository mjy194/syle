#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -g -O1 -fno-pie -no-pie \
 -fno-exceptions -fno-rtti -fsanitize=address,undefined -fno-sanitize-recover=all \
 "$root/hvpp/tests/pci_pt_mapping.cpp" "$root/hvpp/vm/devices/pci_pt_mapping.cpp" -o "$tmp/mapping"
ASAN_OPTIONS=detect_leaks=0 "$tmp/mapping"
printf '%s\n' 'PCI passthrough mapping: C++20 contracts PASS'
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -g -O1 -fno-pie -no-pie \
 -fno-exceptions -fno-rtti -fsanitize=address,undefined -fno-sanitize-recover=all \
 -I"$root/include" "$root/hvpp/tests/pci_pt_policy.cpp" "$root/hvpp/vmm/admit.cpp" -o "$tmp/policy"
ASAN_OPTIONS=detect_leaks=0 "$tmp/policy"
printf '%s\n' 'PCI passthrough policy: C++20 contracts PASS'
cat > "$tmp/policy_c11.c" << 'C11_EOF'
#include "hvpp/pci_pt_policy.h"
#include <assert.h>
#include <string.h>
int main(void) {
    const unsigned bads[] = {9u, 255u, 256u, 257u, 264u};
    for (unsigned i = 0; i < 5u; ++i) {
        enum syle_pci_pt_owner v = (enum syle_pci_pt_owner)bads[i];
        assert(strcmp(syle_pci_pt_owner_reason(v), "host-platform") == 0);
    }
    return 0;
}
C11_EOF
${CC:-cc} -std=c11 -Wall -Wextra -Werror -g -O1 -fno-pie -fsanitize=address,undefined -fno-sanitize-recover=all \
 -I"$root" -c "$tmp/policy_c11.c" -o "$tmp/policy_c11.o"
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -g -O1 -fno-pie -fno-exceptions -fno-rtti \
 -fsanitize=address,undefined -fno-sanitize-recover=all \
 -I"$root/include" -c "$root/hvpp/vmm/admit.cpp" -o "$tmp/devmgr_c11.o"
${CXX:-c++} -fno-pie -no-pie -fsanitize=address,undefined "$tmp/policy_c11.o" "$tmp/devmgr_c11.o" -o "$tmp/policy_c11"
ASAN_OPTIONS=detect_leaks=0 "$tmp/policy_c11"
printf '%s\n' 'PCI passthrough policy: C11 ABI contracts PASS'
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -g -O1 -fno-pie -no-pie \
 -fno-exceptions -fno-rtti -fsanitize=address,undefined -fno-sanitize-recover=all \
 -I"$root/include" "$here/pci_hardware.cpp" "$root"/krnl/devices/pci/*.cpp -o "$tmp/hw"
ASAN_OPTIONS=detect_leaks=0 "$tmp/hw"
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -g -O1 -fno-pie -no-pie \
 -fno-exceptions -fno-rtti -fsanitize=address,undefined -fno-sanitize-recover=all \
 -DSYLE_KERNEL -ffunction-sections -fdata-sections -Wl,--gc-sections \
 -I"$root/include" "$here/pci_dma.cpp" "$root/hvpp/vm/devices/pt_device.cpp" "$root/hvpp/vm/devices/pci_pt_mapping.cpp" "$root"/krnl/devices/pci/*.cpp -o "$tmp/dma"
ASAN_OPTIONS=detect_leaks=0 "$tmp/dma"
printf '%s\n' 'PCI DMA: rollback, quarantine, IOTLB retry and capacity recovery PASS'
printf '%s\n' 'PCI passthrough hardware: direct C++20 contracts PASS'
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -g -O1 -fno-pie -no-pie \
 -fno-exceptions -fno-rtti -fsanitize=address,undefined -fno-sanitize-recover=all \
 "$root/hvpp/tests/pt_device.cpp" "$root/hvpp/vm/devices/pt_device.cpp" "$root/hvpp/vm/devices/pci_pt_mapping.cpp" -o "$tmp/pt_device"
ASAN_OPTIONS=detect_leaks=0 "$tmp/pt_device"
printf '%s\n' 'PCI passthrough device model: BAR callback & MSI-X contracts PASS'
