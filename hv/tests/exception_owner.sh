#!/bin/sh
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
for flags in "" "-DSYLE_WINDOWS_GUEST" "-DSYLE_WINDOWS_GUEST -DSYLE_DEBUG_L1_PF"; do
python3 "$syle_test_root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror $flags -fsanitize=undefined  -fno-sanitize-recover=undefined "$here/exception_owner.c"  "$here/../../hvpp/boot/exception_handler.cpp"  "$here/../../hvpp/vm/vcpu/events.cpp" "$here/../../hvpp/vm/vcpu/guest_apic.cpp" "$here/../../hvpp/vm/vcpu/lapic.cpp" "$here/../../hvpp/vm/vcpu/lapic_timer.cpp" -o "$build/test"
"$build/test"
done
