#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
EFI_INC=${EFI_INC:-${EFI_PREFIX:-/usr}/include/efi}
mkdir -p build
"${CXX:-g++}" -std=c++20 -DSYLE_DIAG_HOST_TEST -DSYLE_DIAG_STANDALONE_TEST \
  -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit \
  -ffunction-sections -fdata-sections -Wall -Wextra -Werror \
  -fsanitize=address,undefined -g -c ../krnl/diag/diag.cpp -o build/ms01_diag.o
"${CC:-gcc}" -I"$EFI_INC" -I"$EFI_INC/x86_64" \
  -ffunction-sections -fdata-sections -Wl,--gc-sections \
  -Wall -Wextra -Werror -fsanitize=address,undefined -g \
  tests/ms01_uart.c build/ms01_diag.o -o build/ms01_uart
ASAN_OPTIONS=detect_leaks=0 ./build/ms01_uart
