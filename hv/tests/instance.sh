#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    "$root/hv/core/instance.c" "$root/hv/guest_control.c" \
    "$root/hv/core/hv.cpp" "$root/hv/core/vm.cpp" "$root/hv/core/vmm.cpp" \
    "$root/hv/tests/instance.c" -o "$build/instance"
ASAN_OPTIONS=detect_leaks=0 "$build/instance"
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    "$root/hv/core/instance.c" "$root/hv/guest_control.c" \
    "$root/hv/core/hv.cpp" "$root/hv/core/vm.cpp" "$root/hv/core/vmm.cpp" \
    "$root/hv/tests/management_resources.c" -o "$build/management"
ASAN_OPTIONS=detect_leaks=0 "$build/management"
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    "$root/hv/core/hv.cpp" "$root/hv/core/vm.cpp" "$root/hv/core/vmm.cpp" \
    "$root/hv/tests/cpp_management.cpp" -o "$build/cpp-management"
ASAN_OPTIONS=detect_leaks=0:handle_sigill=0 "$build/cpp-management"
