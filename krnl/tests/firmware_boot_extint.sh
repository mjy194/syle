#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined "$here/firmware_boot_extint.c" "$here/../../hvpp/vm/irq/firmware_apic_guard.cpp" "$here/../../hvpp/vm/vcpu/lapic.cpp" -I"$here/.." -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
