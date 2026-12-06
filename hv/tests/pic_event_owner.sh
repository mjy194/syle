#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined "$here/pic_event_owner.c" \
 "$here/../linux_pic04_runtime.c" "$here/../pic_master_04_glue.c" \
 "$here/../../hvpp/vm/devices/pic/master.cpp" "$here/../linux_external_irq.c" "$here/../guest_wait.c" "$here/../../hvpp/vm/vcpu/state.cpp" "$here/../../hvpp/hv/hvcpu.cpp" -o "$build/test"
"$build/test"
