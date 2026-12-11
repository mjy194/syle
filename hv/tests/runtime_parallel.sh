#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for extra in "" "-DSYLE_NESTED_VMX"; do
    ${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all \
        -DSYLE_HOST_PARALLEL -DSYLE_RUNTIME_SMP -DSYLE_GUEST_SMP $extra -ffunction-sections -fdata-sections \
        -Wl,--gc-sections,--wrap=syle_hmp_submit_entry,--wrap=syle_hmp_wait_entry,--wrap=fmp_switch_lane \
        "$here/runtime_parallel.cpp" "$root/hvpp/hv/host/host_mp.cpp" "$root/hvpp/hv/host/host_parallel.cpp" \
        "$root/hvpp/hv/host/host_pool.cpp" "$root/hvpp/hv/vmx/nested/vmx_nested_context.cpp" \
        "$root/hvpp/vm/runtime_parallel.cpp" -o "$tmp/test"
    "$tmp/test"
done
