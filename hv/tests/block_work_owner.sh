#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -DSYLE_FIRMWARE_PERSISTENT \
 -fsanitize=undefined -fno-sanitize-recover=undefined -I"$build" \
 "$here/block_work_owner.c" "$here/../../hvpp/vm/persistent_runtime.cpp" "$here/../../hvpp/vm/devices/virtio_blk/work.cpp" "$here/../../hvpp/vm/block_job_adapter.cpp" -o "$build/test"
"$build/test"
