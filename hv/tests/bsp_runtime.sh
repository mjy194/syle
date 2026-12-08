#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all \
    -DSYLE_UEFI_BSP_PROVIDER \
    "$here/bsp_runtime.cpp" "$here/../../hvpp/vm/bsp_runtime.cpp" \
    "$here/../../hvpp/vm/external_irq.cpp" \
    "$here/../../hvpp/vm/irq/firmware_irq_window.cpp" -o "$tmp/test"
"$tmp/test"
