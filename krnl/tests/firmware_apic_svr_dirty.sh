#!/bin/sh
set -eu
syle_resource_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$syle_resource_root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 "$here/../../hv/firmware_layout.c" "$here/../../hv/firmware_memory.c" "$here/../../hvpp/boot/firmware_memory_backing.cpp" "$here/../../hvpp/hv/page_resources.cpp" "$here/../../hvpp/hv/vmx/ept.cpp" "$here/../../hv/firmware_mmio_memory.c" "$here/../../hvpp/vm/vmem/mmio_memory.cpp" \
 "$here/../../hvpp/vm/vmem/guest_mmio_mov.cpp" "$here/../../hv/firmware_apic_guard.c" "$here/../../hvpp/vm/vcpu/guest_apic.cpp" "$here/../../hvpp/vm/vcpu/lapic.cpp" "$here/../../hvpp/vm/vcpu/lapic_timer.cpp" \
 "$here/../../hv/firmware_timer_100m.c" "$here/../../hv/firmware_timer_100m_mmio.c" "$here/../../hv/firmware_dirty_cas.c" \
 "$here/../../hv/firmware_apic_svr_dirty.c" "$here/../../hv/firmware_apic_svr_dirty_transaction.c" "$here/firmware_apic_svr_dirty.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
for file in firmware_apic_svr_dirty firmware_apic_svr_dirty_transaction; do
 ${CC:-cc} -std=c11 -Wall -Wextra -Werror -ffreestanding -fno-builtin -c "$here/../../hv/$file.c" -o "$tmp/$file.o"
done
