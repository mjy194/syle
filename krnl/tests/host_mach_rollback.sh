#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

${CXX:-c++} -std=c++20 -O1 -g -DSYLE_KERNEL \
    -I"$root/include" -I"$root/hv" -I"$root/hvpp" \
    -Wall -Wextra -Werror -no-pie -fsanitize=address,undefined -fno-sanitize-recover=all \
    -ffunction-sections -fdata-sections -Wl,--gc-sections \
    "$here/host_mach_rollback.cpp" \
    "$root/hvpp/hv/hv.cpp" \
    "$root/hvpp/hv/domain.cpp" \
    "$root/hvpp/hv/slat.cpp" \
    "$root/hvpp/hv/vmx/ept.cpp" \
    "$root/hvpp/hv/vmx/nested/nested_ept.cpp" \
    "$root/hvpp/hv/vmx/nested/nested_vmx.cpp" \
    "$root/hvpp/hv/vmx/vp.cpp" \
    "$root/hvpp/hv/vmx/vp_nested.cpp" \
    "$root/hvpp/hv/vmx/session.cpp" \
    "$root/hvpp/hv/vmx/vmx_entry.S" \
    "$root/hvpp/vm/vm.cpp" \
    "$root/hvpp/vm/bus.cpp" \
    "$root/hvpp/vm/pc_board.cpp" \
    "$root/hvpp/vm/scheduler.cpp" \
    "$root/hvpp/vm/vcpu/vcpu.cpp" \
    "$root/hvpp/vm/vmem/vmem.cpp" \
    "$root/hvpp/vm/vmem/guest_access.cpp" \
    "$root/hvpp/vm/irq/virq.cpp" \
    "$root/hvpp/vm/irq/vlapic.cpp" \
    "$root/hvpp/vm/irq/vtimer.cpp" \
    "$root/hvpp/vm/vclock.cpp" \
    "$root/hvpp/vm/devices/fw_devs.cpp" \
    "$root/hvpp/vm/devices/pt_device.cpp" \
    "$root/hvpp/vm/devices/pci_pt_mapping.cpp" \
    "$root/hvpp/vm/devices/acpi_tables.cpp" \
    "$root/hvpp/vm/devices/uart/model.cpp" \
    "$root/hvpp/vm/devices/uart/runtime.cpp" \
    "$root/hvpp/vm/devices/pc_firmware.cpp" \
    "$root/hvpp/vmm.cpp" \
    "$root/hvpp/vmm_memory.cpp" \
    "$root/hvpp/vmm/quota.cpp" \
    "$root/hvpp/vmm/admit.cpp" \
    "$root/hvpp/vmm/assembly.cpp" \
    -o "$tmp/host_mach_rollback"
ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0} "$tmp/host_mach_rollback"
