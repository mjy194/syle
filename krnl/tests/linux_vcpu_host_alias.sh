#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
out="$tmp/test"
cc -std=c11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined "$here/linux_vcpu_host_alias.c" "$here/../../hv/linux_vcpu_host.c" "$here/../../hv/arch/x86/vmx/host.c" "$here/../../hv/linux_vcpu_prepare.c" -o "$out"
ASAN_OPTIONS=detect_leaks=0 "$out"
