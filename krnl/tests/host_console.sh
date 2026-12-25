#!/bin/sh
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$(dirname "$0")/../.."
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
inc=${EFI_INC:-${EFI_PREFIX:-/usr}/include/efi}
flags="-std=c11 -Wall -Wextra -Werror -g -DSYLE_KERNEL -ffunction-sections -fdata-sections -Wl,--gc-sections -fsanitize=address,undefined"
for opt in default terminal; do
 defs=;test "$opt" = default || defs=-DSYLE_HOST_UART_INPUT
 python3 "$syle_test_root/tools/host_cc.py" $flags $defs -I"$inc" -I"$inc/x86_64" \
  krnl/tests/host_console_syscall.cpp hvpp/vm/guest_control.cpp hvpp/vm/vm.cpp hvpp/vm/scheduler.cpp \
  hvpp/vm/vclock.cpp hvpp/hv/hv.cpp hvpp/hv/domain.cpp hvpp/hv/slat.cpp hvpp/vm/vcpu/vcpu.cpp \
  hvpp/vm/irq/vtimer.cpp hvpp/vm/irq/vlapic.cpp hvpp/vm/irq/virq.cpp hvpp/vm/bus.cpp hvpp/vmm.cpp -o "$build/$opt"
 ASAN_OPTIONS=detect_leaks=0 "$build/$opt"
done
${CC:-cc} $flags -I"$inc" -I"$inc/x86_64" krnl/tests/host_uart_runtime.c -o "$build/runtime"
ASAN_OPTIONS=detect_leaks=0 "$build/runtime"
