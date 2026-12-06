#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -DSYLE_WINDOWS_GUEST  "$root/hv/tests/nested_cache_commit.c" "$root/hvpp/hv/vmx/nested/vmx_nested_runtime.cpp"  "$root/hvpp/hv/vmx/nested/nested_vmx.cpp" "$root/hvpp/vm/vcpu/ext/cache.cpp" -o "$tmp/test"
"$tmp/test"
