#!/bin/sh
set -eu
syle_vmx_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$(dirname "$0")/../.."
t=$(mktemp -d);trap 'rm -rf "$t"' EXIT HUP INT TERM
python3 "$syle_vmx_root/tools/host_cc.py" -ffunction-sections -fdata-sections -std=c11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined tests/virtio_ro/vmx_close_barrier_test.c hvpp/boot/linux.cpp hvpp/hv/vmx/session.cpp hv/linux_vcpu_prepare.c -Wl,--gc-sections -o "$t/test"
ASAN_OPTIONS=detect_leaks=0 "$t/test"
