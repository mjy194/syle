#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d /tmp/syle-lpg-test.XXXXXX)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
api=${SESSION_API_DIR:-hv};apic=${GUEST_APIC_API_DIR:-hv};decoder=${MMIO_DECODER_DIR:-hv};devices=${DEVICE_API_DIR:-hv}
decoder_src=hvpp/vm/vmem/guest_mmio_mov.cpp
if [ -n "${MMIO_DECODER_DIR:-}" ]; then decoder_src="$decoder/guest_mmio_mov.c"; fi
apic_model=hvpp/vm/vcpu
apic_ext=cpp
if [ -n "${GUEST_APIC_API_DIR:-}" ]; then
    apic_model=$apic
    if [ ! -f "$apic_model/lapic.cpp" ]; then apic_ext=c; fi
fi
sources="hv/linux_profile_prepare.c hv/linux_profile_activation.c hv/linux_profile_gate.c hv/linux_cpu_profile.c hvpp/vm/vcpu/policy.cpp hv/linux_acpi_reduced_install.c hv/linux_acpi_reduced.c hv/linux_acpi_topology.c hv/linux_apic_dispatch.c hv/linux_ioapic_mmio.c hv/linux_apic_mmio.c hv/linux_apic_msr.c hv/linux_mmio_memory.c hv/linux_guest_irq_adapter.c $apic_model/guest_apic.$apic_ext $apic_model/lapic.$apic_ext $apic_model/lapic_timer.$apic_ext ${DEVICE_API_DIR:-hvpp/vm/devices}/ioapic.cpp $decoder_src"
python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -I"$apic" -I"$decoder" -I"$devices" -I"$api" -Ikrnl -Ihv -fsanitize=address,undefined -g krnl/host-tests/linux_profile_prepare.c $sources -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -I"$apic" -I"$decoder" -I"$devices" -I"$api" -Ikrnl -Ihv -ffreestanding -mgeneral-regs-only -mno-red-zone -c hv/linux_profile_prepare.c -o "$tmp/model.o"
