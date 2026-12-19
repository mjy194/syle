#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

cc -std=c11 -Wall -Wextra -Werror -no-pie -DSYLE_WINDOWS_GUEST "$here/ata_piix_dma.c" -o "$tmp/dma"
"$tmp/dma"

cc -std=c11 -Wall -Wextra -Werror -DSYLE_WINDOWS_GUEST "$here/write_window.c" -o "$tmp/window"
"$tmp/window"

cc -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections \
 -Wl,--gc-sections "$here/xhci_ring.c" -o "$tmp/ring"
"$tmp/ring"
