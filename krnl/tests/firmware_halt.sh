#!/bin/sh
set -eu
syle_resource_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for profile in default windows windows_trace; do
 flags=
 if [ "$profile" != default ]; then flags=-DSYLE_WINDOWS_GUEST; fi
 if [ "$profile" = windows_trace ]; then flags="$flags -DSYLE_TRACE_E1_CR8"; fi
 python3 "$syle_resource_root/tools/host_cc.py" $flags -std=c11 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined -DSYLE_FMM_DE_CONFIG \
  "$here/../../hvpp/vm/vmem/firmware_layout.cpp" "$here/../../hvpp/mach/firmware_memory.cpp" "$here/../../hv/mach_profile.c" "$here/../../hvpp/mach/mach_mem.cpp" "$here/../../hvpp/vm/vmem/firmware_ram_access.cpp" "$here/../../hvpp/hv/host/page_resources.cpp" "$here/../../hvpp/hv/vmx/ept.cpp" "$here/../../hvpp/vm/vmem/firmware_mmio_memory.cpp" "$here/../../hvpp/vm/vmem/mmio_memory.cpp" \
  "$here/../../hvpp/vm/vcpu/firmware_halt.cpp" "$here/../../hvpp/vm/external_irq.cpp" "$here/../../hvpp/vm/irq/firmware_timer_irq_owner.cpp" \
  "$here/../../hvpp/vm/irq/firmware_timer_irq_session.cpp" "$here/../../hvpp/vm/irq/firmware_irq_receipt.cpp" \
  "$here/../../hvpp/vm/irq/firmware_irq_native_evidence.cpp" "$here/../../hvpp/vm/irq/firmware_timer_irq_delivery.cpp" \
  "$here/firmware_halt.c" -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -ffreestanding -fno-builtin \
 -c "$here/../../hvpp/vm/vcpu/firmware_halt.cpp" -o "$tmp/halt.o"
