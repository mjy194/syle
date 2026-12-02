#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
 "$here/../../hv/firmware_layout.c" "$here/../../hv/firmware_memory.c" "$here/../../hv/firmware_vcpu_plan.c" \
 "$here/../../hv/firmware_vcpu_host.c" "$here/../../hv/linux_vcpu_host.c" "$here/../../hv/arch/x86/vmx/host.c" "$here/../../hv/linux_vcpu_prepare.c" \
 "$here/firmware_vcpu_host.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
