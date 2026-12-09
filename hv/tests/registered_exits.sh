#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for flags in "" "-DSYLE_WINDOWS_GUEST" "-DSYLE_WINDOWS_GUEST -DSYLE_DEBUG_L1_PF"; do
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined $flags -I"$tmp" -c "$here/registered_exits.c" -o "$tmp/test.o"
c++ -std=c++20 -DSYLE_TEST_VM_MOCK_CTX -DSYLE_UEFI_BSP_PROVIDER -Wall -Wextra -Werror -fsanitize=address,undefined "$root/hvpp/vm/exit_dispatch.cpp" "$root/hvpp/vm/firmware_dispatch.cpp" "$root/hvpp/mach/firmware_dispatch_bind.cpp" "$root/hvpp/vm/vcpu/instructions.cpp" "$tmp/test.o" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
done
