#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
    -fno-sanitize-recover=undefined "$here/lapic_handoff.c" \
    "$here/../../hvpp/vm/vcpu/lapic_handoff.cpp" "$here/../../hvpp/vm/vcpu/guest_apic.cpp" \
    "$here/../../hvpp/vm/vcpu/lapic.cpp" "$here/../../hvpp/vm/vcpu/lapic_timer.cpp" -o "$build/test"
"$build/test"
