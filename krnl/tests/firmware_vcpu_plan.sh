#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for profile in default windows; do
 flags=
 if [ "$profile" = windows ]; then flags=-DSYLE_WINDOWS_GUEST; fi
 python3 "$here/../../tools/host_cc.py" $flags -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  "$here/../../hvpp/vm/vmem/firmware_layout.cpp" "$here/../../hv/firmware_vcpu_plan.c" "$here/firmware_vcpu_plan.c" -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
${CC:-cc} -std=c11 -Wall -Wextra -Werror -ffreestanding -fno-builtin \
 -c "$here/../../hv/firmware_vcpu_plan.c" -o "$tmp/plan.o"
