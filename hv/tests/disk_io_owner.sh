#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -DSYLE_FIRMWARE_PERSISTENT -DSYLE_BOOT_PERF \
 -fsanitize=undefined -fno-sanitize-recover=undefined -I"$build" -I"$here/../../hvpp" \
 "$here/disk_io_owner.c" "$here/../../hvpp/vm/devices/virtio_blk/rw_transport.cpp" \
 "$here/../../hvpp/vm/devices/virtio_blk/rw_backend.cpp" "$here/../../hvpp/vm/legacy_disk_runtime.cpp" "$here/../../hvpp/vm/devices/disk_exit_adapter.cpp" -o "$build/test"
"$build/test"
