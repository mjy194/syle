#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d /tmp/syle-lgig-test.XXXXXX)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
apic=${GUEST_APIC_API_DIR:-hv};devices=${DEVICE_API_DIR:-hv}
apic_model=hvpp/vm/vcpu
apic_ext=cpp
if [ -n "${GUEST_APIC_API_DIR:-}" ]; then
    apic_model=$apic
    if [ ! -f "$apic_model/lapic.cpp" ]; then apic_ext=c; fi
fi
sources="hv/linux_guest_irq_glue.c hv/linux_guest_irq_adapter.c hvpp/vm/external_irq.cpp hv/linux_apic_msr.c $apic_model/guest_apic.$apic_ext $apic_model/lapic.$apic_ext $apic_model/lapic_timer.$apic_ext ${DEVICE_API_DIR:-hvpp/vm/devices}/ioapic.cpp"
python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -I"$apic" -I"$devices" -Ikrnl -Ihv -fsanitize=address,undefined -g krnl/host-tests/firmware_timer_irq_composition.c $sources -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -I"$apic" -I"$devices" -Ikrnl -Ihv -ffreestanding -mgeneral-regs-only -mno-red-zone -c hv/linux_guest_irq_glue.c -o "$tmp/model.o"
