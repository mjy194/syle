#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
vmx=hvpp/hv/vmx
${CXX:-g++} -std=c++20 -O1 -Wall -Wextra -Werror -fno-rtti -fno-exceptions -no-pie \
    -ffunction-sections -fdata-sections -Wl,--gc-sections -DSYLE_NESTED_VMX -DSYLE_KERNEL -DSYLE_RUNTIME_SMP \
    -fsanitize=address,undefined -fno-sanitize-recover=all -Iinclude -Ihvpp \
    hvpp/tests/nested_lifetime.cpp hvpp/hv/hv.cpp "$vmx/vp.cpp" "$vmx/vp_nested.cpp" "$vmx/session.cpp" \
    "$vmx/ept.cpp" "$vmx/nested/nested_ept.cpp" "$vmx/nested/nested_vmx.cpp" \
    "$vmx/vmx_entry.S" -o "$tmp/nested_lifetime"
ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0} "$tmp/nested_lifetime"
echo 'Nested VMX: restore failure, remote retirement, owner clear and EPT02 invalidation retry PASS'
