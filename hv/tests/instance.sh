#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    "$root/hv/core/instance.c" "$root/hv/guest_control.c" \
    "$root/hvpp/hv/hv.cpp" "$root/hvpp/vm/vm.cpp" "$root/hvpp/vm/vclock.cpp" "$root/hvpp/vm/scheduler.cpp" "$root/hvpp/vm/exit_dispatch.cpp" "$root/hvpp/vmm.cpp" "$root/hvpp/compat/legacy_bridge.cpp" \
    "$root/hv/tests/instance.c" -o "$build/instance"
ASAN_OPTIONS=detect_leaks=0 "$build/instance"
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    "$root/hv/core/instance.c" "$root/hv/guest_control.c" \
    "$root/hvpp/hv/hv.cpp" "$root/hvpp/vm/vm.cpp" "$root/hvpp/vm/vclock.cpp" "$root/hvpp/vm/scheduler.cpp" "$root/hvpp/vm/exit_dispatch.cpp" "$root/hvpp/vmm.cpp" "$root/hvpp/compat/legacy_bridge.cpp" \
    "$root/hv/tests/management_resources.c" -o "$build/management"
ASAN_OPTIONS=detect_leaks=0 "$build/management"
python3 "$root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    "$root/hvpp/hv/hv.cpp" "$root/hvpp/vm/vm.cpp" "$root/hvpp/vm/vclock.cpp" "$root/hvpp/vm/scheduler.cpp" "$root/hvpp/vm/exit_dispatch.cpp" "$root/hvpp/vmm.cpp" "$root/hvpp/compat/legacy_bridge.cpp" \
    "$root/hvpp/tests/cpp_management.cpp" -o "$build/cpp-management"
ASAN_OPTIONS=detect_leaks=0:handle_sigill=0 "$build/cpp-management"
