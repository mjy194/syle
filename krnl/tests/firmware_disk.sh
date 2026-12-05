#!/bin/sh
set -eu
syle_resource_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$syle_resource_root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined "$here/firmware_disk.c" "$here/../../hvpp/vm/devices/virtio_blk/backend.c" "$here/../../hvpp/vm/devices/virtio_blk/transport.c" "$here/../../hvpp/boot/firmware_ram_adapter.c" "$here/../../hv/firmware_memory.c" "$here/../../hvpp/boot/firmware_memory_backing.cpp" "$here/../../hvpp/hv/page_resources.cpp" "$here/../../hvpp/hv/vmx/ept.cpp" "$here/../../hv/firmware_layout.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
