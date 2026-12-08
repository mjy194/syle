#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for profile in default windows; do
 flags=
 if [ "$profile" = windows ]; then flags=-DSYLE_WINDOWS_GUEST; fi
 python3 "$here/../../tools/host_cc.py" $flags -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  "$here/../../hvpp/vm/vmem/firmware_layout.cpp" "$here/../../hvpp/vm/vcpu/firmware_vcpu_plan.cpp" "$here/../../hv/mach_profile.c" "$here/firmware_vcpu_plan.c" -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -ffreestanding -fno-builtin \
 -c "$here/../../hvpp/vm/vcpu/firmware_vcpu_plan.cpp" -o "$tmp/plan.o"
