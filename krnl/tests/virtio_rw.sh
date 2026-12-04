#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined "$here/virtio_rw.c" "$here/../../hvpp/vm/devices/virtio_blk/rw_backend.c" "$here/../../hvpp/vm/devices/virtio_blk/rw_transport.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
cc -std=c11 -Wall -Wextra -Werror -no-pie -DSYLE_WINDOWS_GUEST "$here/ata_piix_dma.c" -o "$tmp/dma"
"$tmp/dma"
cc -std=c11 -Wall -Wextra -Werror -DSYLE_WINDOWS_GUEST "$here/write_window.c" -o "$tmp/window"
"$tmp/window"

# Exercise the freestanding stack switch with the kernel's integer-only ABI.
cc -std=c11 -Wall -Wextra -Werror -O2 -mgeneral-regs-only -mno-red-zone -DSYLE_TEST_USB_TASK -DSYLE_WINDOWS_GUEST "$here/virtio_rw.c" "$here/../../hvpp/vm/devices/virtio_blk/rw_backend.c" "$here/../../hvpp/vm/devices/virtio_blk/rw_transport.c" -o "$tmp/delayed"
"$tmp/delayed"

cc -std=c11 -Wall -Wextra -Werror -ffunction-sections -fdata-sections \
 -Wl,--gc-sections "$here/xhci_ring.c" -o "$tmp/ring"
"$tmp/ring"
