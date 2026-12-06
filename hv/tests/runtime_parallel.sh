#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all     -DSYLE_HOST_PARALLEL -DSYLE_RUNTIME_SMP -DSYLE_GUEST_SMP -ffunction-sections -fdata-sections     -Wl,--gc-sections,--wrap=syle_hmp_submit_entry,--wrap=syle_hmp_wait_entry     "$here/runtime_parallel.cpp" "$root/hvpp/hv/host_mp.cpp" "$root/hvpp/hv/host_parallel.cpp"     "$root/hvpp/hv/host_pool.cpp" "$root/hvpp/vm/runtime_parallel.cpp" -o "$tmp/test"
"$tmp/test"
