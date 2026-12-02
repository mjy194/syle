#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
# Use the kernel integer ABI: this test switches the real USB task stack.
${CC:-cc} -std=c11 -Wall -Wextra -Werror -O2 -mgeneral-regs-only \
 -ffunction-sections -fdata-sections -Wl,--gc-sections \
 "$here/xhci_failure_log.c" -o "$tmp/test"
"$tmp/test"
