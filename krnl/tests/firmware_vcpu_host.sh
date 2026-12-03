#!/bin/sh
set -eu
syle_vmx_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$syle_vmx_root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
 "$here/../../hv/firmware_layout.c" "$here/../../hv/firmware_memory.c" "$here/../../hvpp/hv/page_resources.cpp" "$here/../../hvpp/hv/ept.cpp" "$here/../../hv/firmware_vcpu_plan.c" \
 "$here/../../hvpp/boot/firmware.cpp" "$here/../../hvpp/boot/linux.cpp" "$here/../../hvpp/hv/vmx_session.cpp" "$here/../../hv/linux_vcpu_prepare.c" \
 "$here/firmware_vcpu_host.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
