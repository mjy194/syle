#!/bin/sh
set -eu
syle_vmx_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
out="$tmp/test"
python3 "$syle_vmx_root/tools/host_cc.py" -std=c11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined "$here/linux_vcpu_host_alias.c" "$here/../../hvpp/boot/linux.cpp" "$here/../../hvpp/hv/vmx_session.cpp" "$here/../../hv/linux_vcpu_prepare.c" -o "$out"
ASAN_OPTIONS=detect_leaks=0 "$out"
