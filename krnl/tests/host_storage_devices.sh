#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM

cc -std=c11 -Wall -Wextra -Werror -no-pie -DVRW_BATCH_SECTORS=128u "$here/ata_piix_dma.c" -o "$tmp/dma"
"$tmp/dma"

cc -std=c11 -Wall -Wextra -Werror "$here/write_window.c" -o "$tmp/window16"
"$tmp/window16"

cc -std=c11 -Wall -Wextra -Werror -DVRW_BATCH_SECTORS=128u "$here/write_window.c" -o "$tmp/window128"
"$tmp/window128"

cc -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections \
 -Wl,--gc-sections "$here/xhci_ring.c" -o "$tmp/ring"
"$tmp/ring"
