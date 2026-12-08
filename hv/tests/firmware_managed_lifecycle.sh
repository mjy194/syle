#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

# Compile the real START/STOP handlers, not a copy of the state machine.

build() {
    name=$1; shift
    python3 "$here/../../tools/host_cc.py" -std=c11 -DSYLE_TEST_UMACH_MOCK_MACHINE_BRIDGE -DSYLE_TEST_UMACH_MOCK_VMM -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
        -ffunction-sections -fdata-sections -Wl,--gc-sections -fno-sanitize-recover=all -I"$tmp" "$@" "$here/firmware_managed_lifecycle.c" "$here/../../hvpp/mach/umach.cpp" "$here/../../hvpp/mach/firmware_start.cpp" "$here/../mach_profile.c" -o "$tmp/$name"
}
build serial -DSYLE_FIRMWARE_GRAPHICS
build windows -DSYLE_WINDOWS_GUEST -DSYLE_HOST_PARALLEL -DSYLE_FIRMWARE_PERSISTENT -DSYLE_BOOT_PERF

export ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0}
for test in normal resume-entry-changed resume-machine-fault round-failed graphics-failed stop-before-start stop-flush-failed stop-quiesce-failed start-after-create; do
    "$tmp/serial" "$test"
done
# Separate invocations keep the production function's static state isolated,
# except for the intentional two-generation cases in the same process.
for test in sync-s5 flush-failed busy checkpoint stop-busy stop-checkpoint service-failed ps2-failed; do
    "$tmp/windows" "$test"
done
