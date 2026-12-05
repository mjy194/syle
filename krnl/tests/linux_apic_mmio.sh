#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d /tmp/syle-lamm-test.XXXXXX)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
api=${GUEST_APIC_API_DIR:-hv}
decoder=${MMIO_DECODER_DIR:-hv}
decoder_src=hvpp/vm/vmem/guest_mmio_mov.cpp
if [ -n "${MMIO_DECODER_DIR:-}" ]; then decoder_src="$decoder/guest_mmio_mov.c"; fi
apic_model=hvpp/vm/vcpu
apic_ext=cpp
if [ -n "${GUEST_APIC_API_DIR:-}" ]; then
    apic_model=$api
    if [ ! -f "$apic_model/lapic.cpp" ]; then apic_ext=c; fi
fi
sources="hv/linux_apic_mmio.c hv/linux_apic_msr.c hv/linux_mmio_memory.c $decoder_src $apic_model/guest_apic.$apic_ext $apic_model/lapic.$apic_ext $apic_model/lapic_timer.$apic_ext"
python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -I"$api" -I"$decoder" -fsanitize=address,undefined -g krnl/host-tests/linux_apic_mmio.c $sources -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -I"$api" -I"$decoder" -ffreestanding -mgeneral-regs-only -mno-red-zone -c hv/linux_apic_mmio.c -o "$tmp/model.o"
