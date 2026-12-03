#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined \
    "$root/hvpp/vm/vm.cpp" \
    "$root/hvpp/vm/vclock.cpp" \
    "$root/hvpp/vm/scheduler.cpp" \
    "$root/hvpp/vm/exit_dispatch.cpp" \
    "$root/hvpp/vm/devices/vdev.cpp" \
    "$root/hvpp/vm/devices/hpet.cpp" \
    "$root/hvpp/vm/devices/pit/channel2.c" \
    "$root/hvpp/vm/devices/uart/model.c" \
    "$root/hvpp/vm/devices/pic/masked.c" \
    "$root/hvpp/vm/devices/legacy_isa.c" \
    "$root/hvpp/vm/devices/pit/channel0.c" \
    "$root/hvpp/vm/devices/pic/master.c" \
    "$root/hvpp/vm/devices/uart/runtime.c" \
    "$root/hvpp/tests/exit_dispatch.cpp" \
    -o "$tmp/test"
"$tmp/test"
