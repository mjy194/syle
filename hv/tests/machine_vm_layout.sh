#!/bin/sh
set -eu
repo=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cat >"$tmp/probe" <<'EOF'
#ifdef __cplusplus
extern "C" {
#endif
#include "hv/core/firmware_vm.h"
#ifdef __cplusplus
}
#endif
#include <stddef.h>
#include <stdio.h>
#define FIELD(x) printf("%zu ", offsetof(struct firmware_vm, x))
int main(void) {
    printf("%zu ", sizeof(struct firmware_vm));
    FIELD(bsp); FIELD(bsp.native); FIELD(tsc); FIELD(smp); FIELD(smp.timer_backlog); FIELD(smp.host_cursor);
    FIELD(interrupts); FIELD(rom); FIELD(vm_handle); FIELD(vcpu_count); FIELD(selected_ap);
    FIELD(bsp_halted); FIELD(reported_halt); FIELD(trace_quiet); FIELD(control); FIELD(platform_control);
    FIELD(paging_policy); FIELD(startup_paging_policy); FIELD(memory); FIELD(devices); FIELD(aps);
    FIELD(nested); FIELD(nested_current); FIELD(nested_engine); FIELD(nested_ops); FIELD(nested_enabled);
    puts("");
    return 0;
}
EOF
for lang in c c++; do
    case "$lang" in c) compiler=${CC:-cc}; standard=c11;; c++) compiler=${CXX:-c++}; standard=c++20;; esac
    for flags in "" \
        "-DSYLE_GUEST_SMP -DSYLE_GUEST_VCPU_COUNT=2 -DSYLE_NESTED_VMX" \
        "-DSYLE_GUEST_SMP -DSYLE_GUEST_VCPU_COUNT=4 -DSYLE_WINDOWS_GUEST -DSYLE_WINDOWS_RAM_4G -DSYLE_FIRMWARE_PERSISTENT -DSYLE_HOST_PARALLEL -DSYLE_NESTED_VMX" \
        "-DSYLE_GUEST_SMP -DSYLE_RUNTIME_SMP -DSYLE_HOST_PARALLEL -DSYLE_NESTED_VMX -DSYLE_TRACE_L1_LATENCY" \
        "-DSYLE_GUEST_SMP -DSYLE_GUEST_VCPU_COUNT=2 -DSYLE_NESTED_VMX -DSYLE_TRACE_L2_CLOCK"; do
        $compiler -std="$standard" -I"$repo" -x "$lang" $flags "$tmp/probe" -o "$tmp/layout"
        "$tmp/layout"
    done
done >"$tmp/results"
test "$(wc -l <"$tmp/results")" -eq 10
test "$(sort -u "$tmp/results" | wc -l)" -eq 1
echo "Machine/VM ABI: all five C/C++20 profiles agree (size and offsets): $(head -n1 "$tmp/results")"
