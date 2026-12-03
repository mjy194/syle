#!/bin/sh
set -eu
syle_cache_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$syle_cache_root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 "$root/hv/tests/cache_retire.c" "$root/hvpp/vm/vcpu/ext/cache.cpp" -o "$tmp/test"
"$tmp/test"
