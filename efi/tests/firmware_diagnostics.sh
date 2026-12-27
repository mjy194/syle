#!/usr/bin/env bash
# Production EFI adapter host mocks only; ELF argument is parsed, never executed.
set -euo pipefail
cd "$(dirname "$0")/.."
EFI_INC=${EFI_INC:-${EFI_PREFIX:-/usr}/include/efi}
fixture=${1:?Provide a kernel ELF fixture (read-only)}
mkdir -p build
# Match the ordinary EFI loader's 64 MiB span in efi/CMakeLists.txt.
"${CC:-gcc}" -I"$EFI_INC" -I"$EFI_INC/x86_64" \
  '-DSYLE_KERNEL_MAX_SPAN=(64u*1024u*1024u)' \
  -ffunction-sections -fdata-sections -Wl,--gc-sections -fshort-wchar \
  -Wall -Wextra -Werror -fsanitize=address,undefined -fno-omit-frame-pointer -g \
  tests/firmware_diagnostics.c ../boot/firmware_io.c ../boot/kernel_elf.c -o build/firmware_diagnostics_test
ASAN_OPTIONS="${ASAN_OPTIONS:+$ASAN_OPTIONS:}detect_leaks=0" \
  UBSAN_OPTIONS="${UBSAN_OPTIONS:-halt_on_error=1}" \
  ./build/firmware_diagnostics_test "$fixture"
