#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 "$root/hv/tests/cache_retire.c" "$root/hv/firmware_wbinvd.c" -o "$tmp/test"
"$tmp/test"
