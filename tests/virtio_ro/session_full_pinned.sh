#!/bin/sh
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$(dirname "$0")"
t=$(mktemp -d);trap 'rm -rf "$t"' EXIT HUP INT TERM
flags='-DPMM_TEST_PHYS_BITS=36 -DPNA_HOST_TEST -std=c11 -O1 -Wall -Wextra -Werror -fno-lto -fsanitize=address,undefined -g'
python3 "$syle_test_root/tools/host_cc.py" $flags -c native_candidate.c -o "$t/raw.o"
nm -g --defined-only "$t/raw.o" | awk '$3 ~ /^(pmm_raw_|pmm_owned_|vlm_)/ {print $3}' > "$t/private"
objcopy --localize-symbols="$t/private" "$t/raw.o" "$t/native.o"
 : "${MB_INPUTS:=/workspace/shared/clock-evidence/inputs}"
python3 ../../guest/linux-baseline/check-inputs.py --inputs "$MB_INPUTS" --manifest "$MB_INPUTS/manifest.json"
python3 "$syle_test_root/tools/host_cc.py" -ffunction-sections -fdata-sections $flags ../../hvpp/vm/guest_control.c ../../hvpp/vm/vm.cpp ../hvpp/vm/scheduler.cpp ../../hv/linux_guest_session.c ../../hv/linux_guest_role_binding.c ../../hvpp/boot/linux.cpp ../../hvpp/hv/vmx/pcpu.cpp ../../hv/linux_vcpu_prepare.c ../../hv/linux_guest_memory.c ../../hv/linux_boot.c session_authority.c create_context.c session_full_pinned_test.c "$t/native.o" -Wl,--gc-sections -o "$t/test"
ASAN_OPTIONS=detect_leaks=0 "$t/test" "$MB_INPUTS/bzImage" "$MB_INPUTS/initramfs.cpio"
ASAN_OPTIONS=detect_leaks=0 "$t/test" "$MB_INPUTS/bzImage" "$MB_INPUTS/initramfs.cpio" fail-map
