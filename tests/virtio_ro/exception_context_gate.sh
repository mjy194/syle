#!/bin/sh
set -eu
syle_vmx_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$(dirname "$0")/../.."
t=$(mktemp -d);trap 'rm -rf "$t"' EXIT HUP INT TERM
efi=${EFI_PREFIX:-/workspace/shared/syle-deps/root/usr}/include/efi
mkdir -p "$t/efi/src" "$t/krnl/arch/x86_64";ln -s "$PWD/include" "$t/include"
python3 tests/virtio_ro/exception_context_gate_candidate.py "$t/krnl/arch/x86_64/exceptions.c" --host-bootstrap
# Relative headers for generated source; no public source edits.
ln -s "$PWD/krnl/arch/x86_64/exceptions.h" "$t/krnl/arch/x86_64/exceptions.h";ln -s "$PWD/efi/src/console.h" "$t/efi/src/console.h"
python3 "$syle_vmx_root/tools/host_cc.py" -std=c11 -O1 -Wall -Wextra -Werror -ffunction-sections -fdata-sections -fsanitize=address,undefined -g -I"$efi" -I"$efi/x86_64" -DECG_SOURCE=\""$t/krnl/arch/x86_64/exceptions.c"\" -DLVB_HOST_TEST tests/virtio_ro/exception_context_gate_test.c hvpp/boot/linux.cpp hvpp/hv/vmx/vmx_session.cpp hv/linux_vcpu_prepare.c hvpp/hv/vmx/vmx_native.cpp -Wl,--gc-sections -o "$t/test"
ASAN_OPTIONS=detect_leaks=0 "$t/test"
python3 tests/virtio_ro/exception_context_gate_candidate.py "$t/krnl/arch/x86_64/exceptions.c"
python3 "$syle_vmx_root/tools/host_cc.py" -std=c11 -O1 -Wall -Wextra -Werror -ffreestanding -fshort-wchar -mno-red-zone -mgeneral-regs-only -fno-stack-protector -fno-stack-check -fno-asynchronous-unwind-tables -fno-unwind-tables -fno-pic -fno-pie -mcmodel=small -DSYLE_KERNEL -fno-lto -I"$efi" -I"$efi/x86_64" -c "$t/krnl/arch/x86_64/exceptions.c" -o "$t/native.o"
objdump -d --disassemble=exceptions_owned_context "$t/native.o" > "$t/guard.asm"
for instruction in sidt sgdt str rdmsr; do grep -Eq "[[:space:]]$instruction([[:space:]]|$)" "$t/guard.asm"; done
echo 'native gate candidate kernel ABI/instruction presence PASS; not executed, mapping remains blocked'
