#!/bin/sh
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$(dirname "$0")"
: "${MB_INPUTS:=/workspace/shared/clock-evidence/inputs}"
python3 ../../guest/linux-baseline/check-inputs.py --inputs "$MB_INPUTS" --manifest "$MB_INPUTS/manifest.json"
tmp=$(mktemp -d);trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 managed_bounded_candidate.py ../../hv/linux_guest_role_binding.c "$tmp/binding.c"
python3 boot_source_candidate.py ../../hv/linux_boot.c "$tmp/boot.c"
python3 lgm_bounded_candidate.py ../../hv/linux_guest_memory.c "$tmp/lgm.c"
cc -DPMM_TEST_PHYS_BITS=36 -DPNA_HOST_TEST -std=c11 -O2 -Wall -Wextra -Werror -fno-lto -fsanitize=address,undefined -g -c native_candidate.c -o "$tmp/raw.o"
nm -g --defined-only "$tmp/raw.o" | awk '$3 ~ /^(pmm_raw_|pmm_owned_|vlm_)/ {print $3}' > "$tmp/private"
objcopy --localize-symbols="$tmp/private" "$tmp/raw.o" "$tmp/native.o"
python3 "$syle_test_root/tools/host_cc.py" -DPNA_HOST_TEST -std=c11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined -g -I. -I../../krnl managed_bounded_controller_test.c ../../hvpp/vm/guest_control.c ../../hvpp/vm/vm.cpp ../hvpp/vm/scheduler.cpp session_scope.c source_session.c "$tmp/binding.c" ../../hv/linux_guest_session.c "$tmp/lgm.c" "$tmp/boot.c" ../../hv/linux_guest_memory.c ../../hv/linux_boot.c bounded_span.c "$tmp/native.o" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test" "$MB_INPUTS/bzImage" "$MB_INPUTS/initramfs.cpio"
for failure in 1 35959 68792 identity identity-kernel-size identity-initrd identity-initrd-size identity-cmd;do
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test" "$MB_INPUTS/bzImage" "$MB_INPUTS/initramfs.cpio" "$failure"
done
