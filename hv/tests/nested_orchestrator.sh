#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
n="$root/hvpp/hv/vmx/nested"
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -O1 -g \
 -ffunction-sections -fdata-sections -Wl,--gc-sections -fsanitize=address,undefined -fno-sanitize-recover=all \
 -DSYLE_NESTED_VMX -DSYLE_GUEST_SMP -DSYLE_GUEST_VCPU_COUNT=2 \
 "$root/hvpp/tests/nested_orchestrator.cpp" "$root/hvpp/vm/nested/orchestrator.cpp" \
 "$n/vmx_nested_glue.cpp" "$n/vmx_nested_vmcs_state.cpp" "$n/vmx_nested_insn.cpp" \
 "$n/vmx_nested_shadow_ept.cpp" "$n/vmx_nested_engine.cpp" "$n/nested_ept_sparse.cpp" \
 "$n/nested_ept.cpp" "$n/nested_vmx.cpp" "$n/nested_operand.cpp" "$n/vmx_nested_runtime.cpp" "$n/nested_local_invept.cpp" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
