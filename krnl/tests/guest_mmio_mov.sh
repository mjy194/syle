#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined \
  "$root/hvpp/vm/vmem/guest_mmio_mov.cpp" "$root/krnl/tests/guest_mmio_mov.c" -o "$build/test"
ASAN_OPTIONS=detect_leaks=0 "$build/test"
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -ffreestanding -fno-exceptions -fno-rtti -mno-red-zone \
  -c "$root/hvpp/vm/vmem/guest_mmio_mov.cpp" -o "$build/model.o"
