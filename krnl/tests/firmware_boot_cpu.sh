#!/bin/sh
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
check_cpu() {
python3 "$syle_test_root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined "$@" -DSYLE_FIRMWARE_BOOT_LINUX "$here/firmware_boot_cpu.c" "$here/../../hvpp/vm/vcpu/firmware_boot_cpu.cpp" "$here/../../hvpp/vm/vcpu/firmware_cpu_mode.cpp" "$here/../../hv/mach_profile.c" "$here/../../hvpp/vm/vcpu/firmware_active_cpu_tsc.cpp" "$here/../../hvpp/vm/vcpu/firmware_active_cpu_de.cpp" "$here/../../hvpp/vm/vcpu/firmware_active_cpu.cpp" "$here/../../hvpp/vm/vcpu/firmware_cpu_profile.cpp" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
}
check_cpu
check_cpu -DSYLE_WINDOWS_GUEST
python3 "$syle_test_root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined "$here/linux_gs_commit.c" "$here/../../hvpp/vm/vcpu/msr.cpp" "$here/../../hvpp/vm/vcpu/state.cpp" "$here/../../hvpp/hv/hvcpu.cpp" -o "$tmp/gs"
ASAN_OPTIONS=detect_leaks=0 "$tmp/gs"
cc -std=c11 -Wall -Wextra -Werror -fsanitize=undefined "$here/firmware_windows_msr.c" -o "$tmp/windows-msr"
"$tmp/windows-msr"
python3 "$syle_test_root/tools/host_cc.py" -std=c11 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -fsanitize=undefined "$here/firmware_windows_msr_switch.c" "$syle_test_root/hvpp/hv/abi/msr_list.cpp" "$here/../../hvpp/vm/vcpu/state.cpp" "$here/../../hvpp/hv/hvcpu.cpp" -o "$tmp/windows-msr-switch"
"$tmp/windows-msr-switch"

python3 "$syle_test_root/tools/host_cc.py" -std=c11 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror \
 "$here/firmware_windows_ps2.c" "$syle_test_root/hvpp/vm/devices/ps2_runtime.cpp" -o "$tmp/windows-ps2"
"$tmp/windows-ps2"

python3 - "$here/../../hvpp/hv/vmx/cpu_native.cpp" "$tmp/cpu_pmu.inc" <<'PYPMU'
from pathlib import Path
import sys
s=Path(sys.argv[1]).read_text()
a=s.index('static bool lvn_pmu_probe(');b=s.index('\nstatic bool native_exit_read(',a)
Path(sys.argv[2]).write_text(s[a:b])
PYPMU
python3 "$syle_test_root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -DSYLE_WINDOWS_GUEST -I"$tmp" "$here/guest_pmu.c" "$here/../../hvpp/vm/vcpu/ext/pmu.cpp" -o "$tmp/pmu"
"$tmp/pmu"
