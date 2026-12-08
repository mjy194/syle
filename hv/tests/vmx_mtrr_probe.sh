#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

# 1. Host ASan/UBSan policy unit tests.
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    -DSYLE_MTRR_POLICY_ONLY -DSYLE_VMX_PROBE_POLICY_ONLY \
    "$root/hvpp/hv/vmx/mtrr_memory.cpp" \
    "$root/hvpp/hv/vmx/vmx_probe.cpp" \
    "$root/hvpp/tests/vmx_mtrr_probe.cpp" \
    -o "$tmp/vmx_mtrr_probe"
ASAN_OPTIONS=detect_leaks=0 "$tmp/vmx_mtrr_probe"

# 2. Freestanding C++20 object checks (zero .init_array/.fini_array, zero 128-bit div).
FS_FLAGS="-std=c++20 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only -Wall -Wextra -Werror"
for src in hvpp/hv/vmx/mtrr_memory.cpp hvpp/hv/vmx/vmx_probe.cpp; do
    obj="$tmp/$(basename "$src" .cpp).o"
    ${CXX:-c++} $FS_FLAGS -c "$root/$src" -o "$obj"
    if readelf -S "$obj" | grep -qE "init_array|fini_array"; then
        echo "FAIL: $src emitted .init_array/.fini_array" >&2
        exit 1
    fi
    if nm -u "$obj" | grep -qE "udivti3|divti3"; then
        echo "FAIL: $src imported 128-bit division helper" >&2
        exit 1
    fi
done

echo "VMX MTRR & probe freestanding C++20 contract: PASS"
