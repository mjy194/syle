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
sh hv/tests/vm_io_contracts.sh

# Live kernel/host/device contracts
sh krnl/tests/guest_control.sh
sh krnl/tests/guest_wait.sh
sh krnl/tests/host_ap.sh
sh krnl/tests/host_block.sh
sh krnl/tests/host_console.sh
sh krnl/tests/host_dma.sh
sh krnl/tests/host_i8042.sh
sh krnl/tests/host_smp_boot.sh
sh krnl/tests/host_smp_start.sh
sh krnl/tests/host_smp_topology.sh
sh krnl/tests/host_uart_input.sh
sh krnl/tests/managed_host_context.sh
sh krnl/tests/pci_pt.sh
sh krnl/tests/pic_master_04.sh
sh krnl/tests/pic_master_04_glue.sh
sh krnl/tests/pit0.sh
sh krnl/tests/virtio_rw.sh
sh krnl/tests/xhci_buffers.sh
sh krnl/tests/xhci_failure_log.sh

# Live C-ABI model contracts
run uart-model krnl/tests/linux_uart.c hvpp/vm/devices/uart/model.cpp
run external-irq krnl/tests/linux_external_irq.c hvpp/vm/external_irq.cpp

# Live Ring-3 manager & guest baseline contracts
sh user/mgmt/tests/guest_continuous.sh
sh user/mgmt/tests/guest_resume_probe.sh
sh user/mgmt/tests/guest_shell_probe.sh
sh user/mgmt/tests/guest_terminal.sh
sh guest/linux-baseline/test.sh
