#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for config in serial parallel; do
 flags=''
 if [ "$config" = parallel ]; then flags='-DSYLE_HOST_PARALLEL'; fi
 python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined $flags \
 "$root/hv/tests/diagnostic_vmcs.c" "$root/hvpp/hv/host/host_pool.cpp" -o "$tmp/test"
 "$tmp/test"
done
