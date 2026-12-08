#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined "$here/pic_event_owner.c" \
 "$here/../../hvpp/vm/devices/pic/pic04_runtime.cpp" "$here/../../hvpp/vm/devices/pic/pic_master_04_glue.cpp" \
 "$here/../../hvpp/vm/devices/pic/master.cpp" "$here/../../hvpp/vm/external_irq.cpp" "$here/../../hvpp/vm/guest_wait.cpp" "$here/../../hvpp/vm/vcpu/state.cpp" "$here/../../hvpp/hv/hvcpu.cpp" -o "$build/test"
"$build/test"
