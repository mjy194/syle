#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for flags in "" "-DSYLE_HOST_PARALLEL -DSYLE_FAST_REFERENCE" \
    "-DSYLE_HOST_PARALLEL -DSYLE_FAST_REFERENCE -DSYLE_RUNTIME_SMP -DSYLE_NESTED_VMX"; do
    python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined $flags \
        "$root/hv/tests/host_pool.c" "$root/hvpp/hv/host/host_pool.cpp" -o "$tmp/test"
    UBSAN_OPTIONS=halt_on_error=1 "$tmp/test"
done
