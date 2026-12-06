#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined "$root/hvpp/vm/vcpu/instructions.cpp" "$root/hvpp/tests/instructions.cpp" -o "$tmp/cpu"
ASAN_OPTIONS=detect_leaks=0 "$tmp/cpu"
c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined -ffunction-sections -fdata-sections -Wl,--gc-sections "$root/hvpp/vm/bus.cpp" "$root/hv/tests/pio_device_fixture.cpp" "$root/hvpp/tests/pio_router.cpp" -o "$tmp/pio"
ASAN_OPTIONS=detect_leaks=0 "$tmp/pio"
