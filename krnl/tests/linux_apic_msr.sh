#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d /tmp/syle-lams-test.XXXXXX)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
api=${GUEST_APIC_API_DIR:-hv}
apic_model=hvpp/vm/vcpu
apic_ext=cpp
if [ -n "${GUEST_APIC_API_DIR:-}" ]; then
    apic_model=$api
    if [ ! -f "$apic_model/lapic.cpp" ]; then apic_ext=c; fi
fi
sources="hv/linux_apic_msr.c $apic_model/guest_apic.$apic_ext $apic_model/lapic.$apic_ext $apic_model/lapic_timer.$apic_ext"
python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -I"$api" -fsanitize=address,undefined -g krnl/host-tests/linux_apic_msr.c $sources -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -I"$api" -ffreestanding -mgeneral-regs-only -mno-red-zone -c hv/linux_apic_msr.c -o "$tmp/model.o"
