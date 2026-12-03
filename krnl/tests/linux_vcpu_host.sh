#!/bin/sh
set -eu
syle_vmx_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
out="$tmp/test"
mkdir -p "$(dirname "$out")"
python3 "$syle_vmx_root/tools/host_cc.py" -std=c11 -O2 -Wall -Wextra -Werror -fsanitize=address,undefined "$here/linux_vcpu_host.c" "$here/../../hvpp/boot/linux.cpp" "$here/../../hvpp/hv/vmx_session.cpp" "$here/../../hv/linux_vcpu_prepare.c" -o "$out"
ASAN_OPTIONS=detect_leaks=0 "$out"
${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -O2 -Wall -Wextra -Werror -ffreestanding -fno-stack-protector -mgeneral-regs-only -mno-red-zone -c "$here/../../hvpp/boot/linux.cpp" -o "$out.o"
${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -O2 -Wall -Wextra -Werror -ffreestanding -fno-stack-protector -mgeneral-regs-only -mno-red-zone -c "$here/../../hvpp/hv/vmx_session.cpp" -o "$out.vmx.o"
