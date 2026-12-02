#!/bin/sh
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
check_cpu() {
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined "$@" -DSYLE_FIRMWARE_BOOT_LINUX "$here/firmware_boot_cpu.c" "$here/../../hv/firmware_boot_cpu.c" "$here/../../hv/firmware_cpu_mode.c" "$here/../../hv/firmware_active_cpu_tsc.c" "$here/../../hv/firmware_active_cpu_de.c" "$here/../../hv/firmware_active_cpu.c" "$here/../../hv/firmware_cpu_profile.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
}
check_cpu
check_cpu -DSYLE_M2_WINDOWS
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined "$here/linux_gs_commit.c" "$here/../../hv/linux_gs_commit.c" "$here/../../hv/linux_vcpu_msr.c" -o "$tmp/gs"
ASAN_OPTIONS=detect_leaks=0 "$tmp/gs"
cc -std=c11 -Wall -Wextra -Werror -fsanitize=undefined "$here/firmware_windows_msr.c" -o "$tmp/windows-msr"
"$tmp/windows-msr"
python3 "$syle_test_root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined "$here/firmware_windows_msr_switch.c" "$here/../../hv/linux_vcpu_state.c" "$here/../../hv/cpu/hvcpu.cpp" -o "$tmp/windows-msr-switch"
"$tmp/windows-msr-switch"

cc -std=c11 -Wall -Wextra -Werror "$here/firmware_windows_ps2.c" -o "$tmp/windows-ps2"
"$tmp/windows-ps2"

cc -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -DSYLE_M2_WINDOWS "$here/guest_pmu.c" -o "$tmp/pmu"
"$tmp/pmu"
