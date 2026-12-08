#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$root/tools/host_cc.py" -std=c11 -DSYLE_TEST_UMACH_MOCK_VMM -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined     -ffunction-sections -fdata-sections -Wl,--gc-sections -fno-sanitize-recover=all     "$root/hvpp/tests/machine_control.cpp" "$root/hvpp/mach/firmware_machine.cpp" "$root/hvpp/vm/vmem/execution_sync.cpp" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
for shape in base host-only wide serial; do
    set --
    case "$shape" in
        host-only) set -- -DSYLE_HOST_PARALLEL ;;
        wide) set -- -DSYLE_WINDOWS_GUEST -DSYLE_HOST_PARALLEL -DSYLE_WINDOWS_RAM_4G -DEXPECT_EXTENDED -DEXPECT_HIGH_RAM -DEXPECT_TSC_SYNC ;;
        serial) set -- -DSYLE_WINDOWS_GUEST -DEXPECT_TSC_SYNC ;;
    esac
    "${CC:-cc}" -std=c11 -Wall -Wextra -Werror "$@" "$root/hv/tests/machine_profile.c" "$root/hv/mach_profile.c" -o "$tmp/profile"
    "$tmp/profile"
done
echo 'Machine profile flags: base, host-only, 4 GiB parallel, and serial extended profile PASS'
