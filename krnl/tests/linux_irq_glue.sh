#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d /tmp/syle-lig-test.XXXXXX)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -Ikrnl -Ihv -fsanitize=address,undefined -g krnl/host-tests/linux_irq_glue.c hv/linux_irq_glue.c hv/linux_external_irq.c -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -Ikrnl -Ihv -ffreestanding -mgeneral-regs-only -mno-red-zone -c hv/linux_irq_glue.c -o "$tmp/glue.o"
devices=${DEVICE_API_DIR:-hv}
python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -I"$devices" -Ikrnl -Ihv -fsanitize=address,undefined -g krnl/host-tests/linux_irq_glue_devices.c hv/linux_irq_glue.c hv/linux_external_irq.c hv/linux_irq_adapter.c "$devices/lapic.c" "${DEVICE_API_DIR:-hvpp/vm/devices}/ioapic.cpp" -o "$tmp/devices"
ASAN_OPTIONS=detect_leaks=0 "$tmp/devices"
