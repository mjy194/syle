#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for config in serial parallel; do
 flags=''
 if [ "$config" = parallel ]; then flags='-DSYLE_M2_HOST_PARALLEL'; fi
 ${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined $flags \
 "$root/hv/tests/firmware_resources.c" -o "$tmp/test"
 "$tmp/test"
done
