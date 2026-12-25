#!/bin/sh
set -eu
repo=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$repo"
t=$(mktemp -d);trap 'rm -rf "$t"' EXIT HUP INT TERM
efi=${EFI_INC:-${EFI_PREFIX:-/workspace/shared/syle-deps/root/usr}/include/efi}
if test -z "${EFI_INC:-}${EFI_PREFIX:-}" && ! test -r "$efi/efi.h"; then
 efi=/usr/include/efi
 test -r "$efi/efi.h" || efi=$repo/efi/build/win11-queue-recheck/deps/usr/include/efi
fi
test -r "$efi/efi.h" || { echo "GNU-EFI headers missing: $efi/efi.h" >&2;exit 1; }
# A linked user directory must fail before either source is written. Use a
# disposable stand-in so even a regression cannot overwrite repository files.
mkdir -p "$t/linked/krnl" "$t/original"
ln -s "$t/original" "$t/linked/krnl/user"
if python3 tests/virtio_ro/nmi_guard_candidate.py "$t/linked" --patched --probe 2>"$t/refusal"; then
 echo 'linked candidate directory accepted' >&2; exit 1
fi
grep -q 'refusing linked or existing candidate path' "$t/refusal"
test ! -e "$t/original/ring3.cpp"
test ! -e "$t/linked/krnl/arch/x86_64/exceptions.c"
for variant in baseline patched; do
 patch='';test "$variant" = baseline || patch='--patched'
 for mode in host kernel; do
  tree=$t/$variant/$mode
  mkdir -p "$tree/krnl/user" "$tree/krnl/arch/x86_64" "$tree/efi"
  for path in include efi/src krnl/boot krnl/mem krnl/paging krnl/user/ring3.hpp krnl/arch/x86_64/exceptions.h; do
   ln -s "$repo/$path" "$tree/$path"
  done
  host='';test "$mode" = kernel || host='--host'
  python3 tests/virtio_ro/nmi_guard_candidate.py "$tree" $host $patch
 done
 tree=$t/$variant/host
 python3 tools/host_cc.py -std=c11 -O1 -Wall -Wextra -Werror -ffunction-sections -fdata-sections \
  -fsanitize=address,undefined -g -I"$efi" -I"$efi/x86_64" \
  "$tree/krnl/arch/x86_64/exceptions.c" "$tree/krnl/user/ring3.cpp" \
  hvpp/vm/guest_control.cpp hvpp/vm/vm.cpp hvpp/vm/bus.cpp hvpp/vm/vcpu/vcpu.cpp \
  hvpp/vm/scheduler.cpp hvpp/vm/vclock.cpp hvpp/vm/irq/vtimer.cpp hvpp/vm/irq/vlapic.cpp hvpp/vm/irq/virq.cpp \
  hvpp/hv/hv.cpp hvpp/hv/domain.cpp hvpp/hv/slat.cpp hvpp/vmm.cpp \
  tests/virtio_ro/nmi_guard_path_test.c -Wl,--gc-sections -o "$tree/test"
 expected=1;test "$variant" = baseline || expected=0
 ASAN_OPTIONS=detect_leaks=0 "$tree/test" 2 3 "$expected" 0
 ASAN_OPTIONS=detect_leaks=0 "$tree/test" 2 3 "$expected" 0 running
 ASAN_OPTIONS=detect_leaks=0 "$tree/test" 2 3 "$expected" 1
 ASAN_OPTIONS=detect_leaks=0 "$tree/test" 2 0 0 0
 ASAN_OPTIONS=detect_leaks=0 "$tree/test" 14 3 1 0
 ASAN_OPTIONS=detect_leaks=0 "$tree/test" 13 3 1 0
 ASAN_OPTIONS=detect_leaks=0 "$tree/test" 14 0 0 0
 # Compile the unmodified privileged instructions separately from the host mocks.
 tree=$t/$variant/kernel
 flags='-O1 -ffreestanding -fshort-wchar -mno-red-zone -mgeneral-regs-only -fno-stack-protector -fno-pic -fno-pie -mcmodel=small -DSYLE_KERNEL -fno-lto'
 cc -std=c11 $flags -I"$efi" -I"$efi/x86_64" -c "$tree/krnl/arch/x86_64/exceptions.c" -o "$tree/exceptions.o"
 c++ -std=c++20 $flags -I"$repo/include" -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit \
  -c "$tree/krnl/user/ring3.cpp" -o "$tree/ring3.o"
 ld -r "$tree/exceptions.o" "$tree/ring3.o" -o "$tree/guard.o"
 nm "$tree/guard.o" | grep -q ' T ring3_fault$'
done
echo 'isolated vector2 candidate: host path + kernel ABI compile/link PASS; default source unchanged, no NMI execution'
