#!/bin/sh
set -eu
syle_vmx_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$syle_vmx_root/tools/host_cc.py" -DPMM_TEST_PHYS_BITS=36 -DPNA_HOST_TEST -DVLM_SLOTS=2 -std=c11 -O2 -Wall -Wextra -Werror -fno-lto -fsanitize=address,undefined -g -c native_candidate.c -o "$tmp/raw.o"
nm -g --defined-only "$tmp/raw.o" | awk '$3 ~ /^(pmm_raw_|pmm_owned_|vlm_)/ {print $3}' > "$tmp/private"
objcopy --localize-symbols="$tmp/private" "$tmp/raw.o" "$tmp/native.o"
python3 "$syle_vmx_root/tools/host_cc.py" -ffunction-sections -fdata-sections -DPNA_HOST_TEST -DVLM_SLOTS=2 -std=c11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -g vmx_role_host_test.c ../../hvpp/boot/linux.cpp ../../hvpp/hv/vmx/pcpu.cpp ../../hv/linux_vcpu_prepare.c "$tmp/native.o" -Wl,--gc-sections -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
