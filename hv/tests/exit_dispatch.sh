#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
    "$root/hvpp/vm/vm.cpp" \
    "$root/hvpp/vm/vclock.cpp" \
    "$root/hvpp/vm/scheduler.cpp" \
    "$root/hvpp/vm/exit_dispatch.cpp" \
    "$root/hvpp/tests/exit_dispatch.cpp" \
    -o "$tmp/test"
"$tmp/test"
