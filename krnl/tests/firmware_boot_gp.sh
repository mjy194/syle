#!/bin/sh
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
sh "$here/../../hv/tests/gp_event.sh"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$syle_test_root/tools/host_cc.py" -std=c11 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -fsanitize=address,undefined "$here/firmware_boot_gp.c" "$here/../../hvpp/vm/vcpu/firmware_gp_policy.cpp" "$here/../../hvpp/vm/vcpu/events.cpp" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only -mno-red-zone -I"$here/.." -c "$here/../../hvpp/vm/vcpu/firmware_gp_policy.cpp" -o "$tmp/gp.o"

${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only -mno-red-zone -c "$here/../../hvpp/vm/vcpu/events.cpp" -o "$tmp/gp-event.o"
