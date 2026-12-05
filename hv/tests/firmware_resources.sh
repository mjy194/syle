#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$root/tools/extract_firmware_adapter.py" host_pool "$tmp/firmware_host_pool_test.inc"
for config in serial parallel; do
 flags=''
 if [ "$config" = parallel ]; then flags='-DSYLE_HOST_PARALLEL'; fi
 python3 "$root/tools/host_cc.py" -I"$tmp" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined $flags \
 "$root/hv/tests/firmware_resources.c" "$root/hvpp/hv/host_pool_resources.cpp" -o "$tmp/test"
 "$tmp/test"
done
