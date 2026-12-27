#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p build
# Image fixtures use the ordinary EFI loader's 64 MiB span (efi/CMakeLists.txt).
# Keep exercising the header's default limit for the standalone parser suite.
span_flag=
if [ "$#" -eq 1 ]; then span_flag='-DSYLE_KERNEL_MAX_SPAN=(64u*1024u*1024u)'; fi
cc -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -fno-omit-frame-pointer ${span_flag:+"$span_flag"} kernel_elf.c tests/kernel_elf.c -o build/kernel-elf-test
ASAN_OPTIONS=detect_leaks=0 ./build/kernel-elf-test "$@"
