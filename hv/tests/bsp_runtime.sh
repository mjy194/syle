#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for source in firmware_irq_window linux_external_irq; do
    ${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all \
        -c "$here/../$source.c" -o "$tmp/$source.o"
done
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=undefined -fno-sanitize-recover=all \
    -DSYLE_UEFI_BSP_PROVIDER \
    "$here/bsp_runtime.cpp" "$here/../../hvpp/vm/bsp_runtime.cpp" \
    "$tmp/firmware_irq_window.o" "$tmp/linux_external_irq.o" -o "$tmp/test"
"$tmp/test"
