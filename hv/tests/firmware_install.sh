#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 - "$here/../firmware_managed.inc" "$build/install.inc" <<'PY'
from pathlib import Path
import sys
s = Path(sys.argv[1]).read_text()
Path(sys.argv[2]).write_text(s[s.index('bool firmware_managed_install(void){'):])
PY
for config in default windows runtime; do
    flags=''
    case "$config" in
      windows) flags='-DSYLE_M2_WINDOWS -DSYLE_M2_DUAL_VCPU -DSYLE_M2_VCPU_COUNT=4 -DSYLE_M2_HOST_PARALLEL -DSYLE_M2_NESTED';;
      runtime) flags='-DSYLE_M2_RUNTIME_SMP -DSYLE_M2_DUAL_VCPU -DSYLE_M2_VCPU_COUNT=4 -DSYLE_M2_HOST_PARALLEL -DSYLE_M2_NESTED';;
    esac
    python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
        -fno-sanitize-recover=undefined $flags -I"$build" "$here/firmware_install.c" -o "$build/test"
    "$build/test"
    python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
        -fno-sanitize-recover=undefined $flags -I"$build" \
        "$here/firmware_registration.c" "$here/../core/instance.c" \
        "$here/../../hvpp/vm/guest_control.c" "$here/../../hvpp/hv/hv.cpp" \
        "$here/../../hvpp/vm/vm.cpp" "$here/../../hvpp/vm/vclock.cpp" "$here/../../hvpp/vm/scheduler.cpp" "$here/../../hvpp/vm/exit_dispatch.cpp" "$here/../../hvpp/vmm.cpp" "$here/../../hvpp/vmm_cpu.cpp" "$here/../../hvpp/compat/cpu_bridge.cpp" "$here/../../hvpp/vm/vcpu/state.cpp" "$here/../../hvpp/hv/hvcpu.cpp" "$here/../../hvpp/compat/legacy_bridge.cpp" \
        "$here/../../hvpp/compat/device_bridge.cpp" \
        "$here/../../hvpp/vm/devices/vdev.cpp" \
        "$here/../../hvpp/vm/devices/pio_adapters.cpp" \
        "$here/../../hvpp/vm/devices/hpet.cpp" \
        "$here/../../hvpp/vm/devices/pit/channel2.c" \
        "$here/../../hvpp/vm/devices/pit/channel0.c" \
        "$here/../../hvpp/vm/devices/pic/masked.c" \
        "$here/../../hvpp/vm/devices/pic/master.c" \
        "$here/../../hvpp/vm/devices/uart/model.c" \
        "$here/../../hvpp/vm/devices/uart/runtime.c" \
        "$here/../../hvpp/vm/devices/legacy_isa.c" -o "$build/registration"
    "$build/registration"
done
