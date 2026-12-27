#!/bin/sh
# Host-only contracts. No VM, guest, QEMU or firmware execution.
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$root"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0}
run() {
 name=$1; shift
 python3 "$syle_test_root/tools/host_cc.py" -std=c11 -Ikrnl -Ihv -Ihvpp -Wall -Wextra -Werror -fsanitize=address,undefined -g "$@" -o "$tmp/$name"
 "$tmp/$name"
}

# Pure C++20 core architecture closure & freestanding contracts
sh hv/tests/arch_closure.sh
sh hv/tests/hv_core_design.sh
sh hv/tests/vmx_entry_state.sh
sh hv/tests/session_sharing.sh
sh hv/tests/nested_lifetime.sh
sh hv/tests/hvm_scalar_io.sh
sh hv/tests/hvm_scalar_io.sh memory-boundary
sh hv/tests/domain_stress.sh
sh hv/tests/multi_vm.sh
sh hv/tests/umach_rollback.sh
sh hv/tests/migration.sh
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    hvpp/tests/cpu_pool.cpp -o "$tmp/cpu_pool"
"$tmp/cpu_pool"
python3 -B experiments/m6-smp/test-check-pool.py
sh krnl/tests/host_mem_domains.sh
sh hv/tests/hvm_scalar_io.sh vmx-native-turns
sh hv/tests/vm_io_contracts.sh

# Live kernel/host/device contracts
sh krnl/tests/guest_control.sh
sh krnl/tests/host_ap.sh
sh krnl/tests/cpu_ap.sh
sh krnl/tests/cpu_workers.sh
sh krnl/tests/hv_host_lifetime.sh
sh krnl/tests/memory_model.sh
sh krnl/tests/memory_service.sh
sh krnl/tests/host_block.sh
sh boot/tests/second_disk.sh
sh krnl/tests/host_console.sh
sh krnl/tests/host_dma.sh
sh krnl/tests/host_i8042.sh
sh krnl/tests/host_smp_topology.sh
sh krnl/tests/host_storage_devices.sh
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    krnl/tests/virtio_irq.cpp hvpp/vm/devices/virtio_blk/transport.cpp hvpp/vm/devices/virtio_blk/backend.cpp \
    -o "$tmp/virtio_irq"
"$tmp/virtio_irq"
sh krnl/tests/host_uart_input.sh
sh krnl/tests/managed_host_context.sh
sh krnl/tests/pci_pt.sh
sh krnl/tests/xhci_buffers.sh
sh krnl/tests/xhci_failure_log.sh

# Live C-ABI model contracts
run uart-model krnl/tests/linux_uart.c hvpp/vm/devices/uart/model.cpp

# Live Ring-3 manager & guest baseline contracts
sh user/mgmt/tests/guest_continuous.sh
sh user/mgmt/tests/firmware_lifecycle.sh
sh user/mgmt/tests/guest_resume_probe.sh
sh user/mgmt/tests/guest_shell_probe.sh
sh user/mgmt/tests/guest_terminal.sh
sh guest/linux-baseline/test.sh
