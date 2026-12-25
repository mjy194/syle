#!/bin/sh
set -eu
cd "$(dirname "$0")"
t=$(mktemp -d);trap 'rm -rf "$t"' EXIT HUP INT TERM
flags='-DPMM_TEST_PHYS_BITS=36 -DPNA_HOST_TEST -std=c11 -O1 -Wall -Wextra -Werror -fno-lto -fsanitize=address,undefined -g'
sh native_compile.sh "$t/raw.o" $flags
nm -g --defined-only "$t/raw.o" | awk '$3 ~ /^(pmm_raw_|pmm_owned_|vlm_)/ {print $3}' > "$t/private"
objcopy --localize-symbols="$t/private" "$t/raw.o" "$t/native.o"
python3 ../../tools/host_cc.py $flags -DVNMAP_HOST_TEST -DSYLE_MTRR_POLICY_ONLY native_map_candidate.c native_map_candidate_test.c native_map_paging.cpp ../../krnl/paging/page.cpp mtrr_test_adapter.cpp ../../hvpp/hv/vmx/mtrr_memory.cpp scoped_access.c session_authority.c create_context.c "$t/native.o" -o "$t/test"
ASAN_OPTIONS=detect_leaks=0 "$t/test"
for failure in read-only pat mtrr wrongpa absent la57 user; do ASAN_OPTIONS=detect_leaks=0 "$t/test" "$failure"; done
