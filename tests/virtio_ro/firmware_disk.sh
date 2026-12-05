#!/bin/sh
set -eu
syle_resource_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
cd "$(dirname "$0")"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$syle_resource_root/tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -pedantic -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer firmware_ram_adapter.c firmware_disk_test.c backend.c transport.c ../../hv/firmware_memory.c ../../hvpp/boot/firmware_memory_backing.cpp ../../hvpp/hv/page_resources.cpp ../../hvpp/hv/vmx/ept.cpp ../../hv/firmware_layout.c -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
