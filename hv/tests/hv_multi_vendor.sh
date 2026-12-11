#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -DSYLE_NESTED_VMX -c "$root/hvpp/hv/vmx/nested/nested_vmx.cpp" -o "$tmp/nested_vmx.o"
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -DSYLE_NESTED_VMX -c "$root/hvpp/hv/vmx/nested/nested_ept.cpp" -o "$tmp/nested_ept.o"
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -DSYLE_NESTED_VMX -c "$root/hvpp/hv/vmx/nested/nested_operand.cpp" -o "$tmp/nested_operand.o"
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -DSYLE_NESTED_VMX -c "$root/hvpp/hv/vmx/nested/nested_local_invept.cpp" -o "$tmp/nested_local_invept.o"
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -ffreestanding -fno-exceptions -fno-rtti \
    -fsanitize=address,undefined -c "$root/hvpp/vm/vcpu/lapic.cpp" -o "$tmp/lapic.o"
c++ -std=c++20 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -fsanitize=address,undefined -DSYLE_NESTED_VMX     "$root/hvpp/hv/hv.cpp"     "$root/hvpp/hv/hvcpu.cpp"      "$root/hvpp/hv/vmx/ept.cpp"     "$root/hvpp/hv/vmx/vmx_backend.cpp" "$root/hvpp/hv/vmx/vmx_session.cpp"     "$root/hvpp/hv/vmx/nested/vmx_nested_engine.cpp"     "$root/hvpp/hv/vmx/nested/vmx_nested_insn.cpp"     "$root/hvpp/hv/vmx/nested/vmx_nested_vmcs_state.cpp"     "$root/hvpp/hv/vmx/nested/vmx_nested_shadow_ept.cpp"     "$root/hvpp/hv/vmx/nested/vmx_nested_parallel.cpp" "$root/hvpp/hv/host/host_mp.cpp"     "$root/hvpp/hv/svm/svm_backend.cpp"     "$root/hvpp/hv/svm/svm_nested_engine.cpp"     "$root/hvpp/vm/exit_dispatch.cpp"     "$root/hvpp/vm/vcpu/state.cpp"     "$root/hvpp/vm/devices/platform_chipset.cpp"     "$root/hvpp/vm/vcpu/irq_router.cpp"     "$root/hvpp/mach/umach.cpp"     "$tmp/nested_vmx.o"     "$tmp/nested_ept.o"     "$tmp/nested_operand.o"     "$tmp/nested_local_invept.o"     "$root/hvpp/vm/devices/acpi_tables.cpp" \
    "$root/hvpp/hv/vmx/nested/vmx_nested_runtime.cpp" "$root/hvpp/vm/l1_latency_monitor.cpp"     "$tmp/lapic.o" "$root/hvpp/tests/hv_multi_vendor.cpp" "$root/hvpp/tests/umach_api.cpp"     -o "$tmp/test"
"$tmp/test"
