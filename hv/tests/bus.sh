#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cxx=${CXX:-c++}
"$cxx" -std=c++20 -Wall -Wextra -Werror -ffreestanding -fno-exceptions -fno-rtti     -fno-threadsafe-statics -fno-use-cxa-atexit -mno-red-zone -mgeneral-regs-only     -x c++ -c -o "$tmp/header.o" - <<CPP
#include "$root/hvpp/vm/bus.hpp"
constinit syle::bus unbound;
CPP
"$cxx" -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
    -ffunction-sections -fdata-sections -Wl,--gc-sections \
    "$root/hvpp/tests/bus.cpp" "$root/hvpp/vm/bus.cpp" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
printf '%s\n' 'bus: freestanding API, PIO/MMIO/PCI routing, IRQ peek, tick failure, passthrough bridge PASS'
