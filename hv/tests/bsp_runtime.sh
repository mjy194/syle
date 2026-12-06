#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all \
    "$here/bsp_runtime.cpp" "$here/../../hvpp/vm/bsp_runtime.cpp" -o "$tmp/test"
"$tmp/test"
