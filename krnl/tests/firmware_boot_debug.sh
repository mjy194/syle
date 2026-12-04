#!/bin/sh
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$syle_test_root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined "$here/firmware_boot_debug.c" "$here/../../hvpp/vm/vcpu/ext/debug.cpp" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only -mno-red-zone -c "$here/../../hvpp/vm/vcpu/ext/debug.cpp" -o "$tmp/debug.o"
python3 "$syle_test_root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -DSYLE_WINDOWS_GUEST "$here/firmware_boot_debug.c" "$here/../../hvpp/vm/vcpu/ext/debug.cpp" -o "$tmp/windows"
"$tmp/windows"
