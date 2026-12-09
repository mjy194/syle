#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all \
    -DSYLE_HOST_PARALLEL -DSYLE_RUNTIME_SMP -DSYLE_GUEST_SMP -ffunction-sections -fdata-sections \
    -Wl,--gc-sections "$here/host_mp.cpp" "$root/hvpp/hv/host/host_mp.cpp" "$root/hvpp/hv/host/host_parallel.cpp" \
    "$root/hvpp/hv/host/host_pool.cpp" "$root/hvpp/vm/runtime_parallel.cpp" "$root/hv/mach_profile.c" -o "$tmp/test"
"$tmp/test"
