#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined -DSYLE_NESTED_VMX -c     "$root/hvpp/hv/vmx/nested/nested_vmx.c" -o "$tmp/nested_vmx.o"
cc -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined -DSYLE_NESTED_VMX -c     "$root/hvpp/hv/vmx/nested/nested_ept.c" -o "$tmp/nested_ept.o"
cc -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined -DSYLE_NESTED_VMX -c     "$root/hvpp/hv/vmx/nested/nested_operand.c" -o "$tmp/nested_operand.o"
cc -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined -DSYLE_NESTED_VMX -c     "$root/hvpp/hv/vmx/nested/nested_local_invept.c" -o "$tmp/nested_local_invept.o"
for source in guest_apic lapic lapic_timer; do
    ${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -ffreestanding -fno-exceptions -fno-rtti \
        -fsanitize=address,undefined -c "$root/hvpp/vm/vcpu/$source.cpp" -o "$tmp/$source.o"
done
c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -DSYLE_NESTED_VMX     "$root/hvpp/hv/hv.cpp"     "$root/hvpp/hv/hvcpu.cpp"     "$root/hvpp/hv/passthrough.cpp"     "$root/hvpp/hv/vmx/ept.cpp"     "$root/hvpp/hv/vmx/vmx_backend.cpp"     "$root/hvpp/hv/vmx/nested/vmx_nested_engine.cpp"     "$root/hvpp/hv/vmx/nested/vmx_nested_insn.cpp"     "$root/hvpp/hv/vmx/nested/vmx_nested_vmcs_state.cpp"     "$root/hvpp/hv/vmx/nested/vmx_nested_shadow_ept.cpp"     "$root/hvpp/hv/vmx/nested/vmx_nested_parallel.cpp"     "$root/hvpp/hv/svm/svm_backend.cpp"     "$root/hvpp/hv/svm/svm_nested_engine.cpp"     "$root/hvpp/vm/exit_dispatch.cpp"     "$root/hvpp/vm/vcpu/state.cpp"     "$root/hvpp/vm/devices/platform_chipset.cpp"     "$root/hvpp/vm/vcpu/irq_router.cpp"     "$root/hvpp/boot/uefi_machine.cpp"     "$tmp/nested_vmx.o"     "$tmp/nested_ept.o"     "$tmp/nested_operand.o"     "$tmp/nested_local_invept.o"     "$root/hvpp/vm/devices/acpi_tables.cpp" \
    "$root/hvpp/hv/vmx/nested/vmx_nested_runtime.cpp" "$root/hvpp/boot/l1_latency_monitor.cpp" "$root/hvpp/vm/vcpu/lapic_register.cpp"     "$tmp/guest_apic.o" "$tmp/lapic.o" "$tmp/lapic_timer.o" "$root/hvpp/tests/hv_multi_vendor.cpp"     -o "$tmp/test"
"$tmp/test"
