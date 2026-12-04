#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
cat > "$build/check.c" <<'C'
#include "include/syle/host_block.h"
#include "krnl/virtio_blk/ata_pio.h"
#include "krnl/virtio_blk/xhci_bot.h"
#if defined(SYLE_VIRTIO_RW_BACKEND_H) || defined(SYLE_HOST_VIRTIO_RO_H)
#error Host storage headers must not import Guest virtqueue models
#endif
_Static_assert(sizeof(((struct vrw_batch *)0)->bytes)==512u*VRW_BATCH_SECTORS,"batch ABI");
C
for config in default windows; do
 flags=''
 if [ "$config" = windows ]; then flags='-DSYLE_WINDOWS_GUEST'; fi
 ${CC:-cc} -std=c11 -Wall -Wextra -Werror -ffreestanding $flags -I"$root" \
  -c "$build/check.c" -o "$build/$config.o"
done
printf '%s\n' 'Host block headers: ATA/xHCI import no Guest queue models PASS'
