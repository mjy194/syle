#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined "$here/../../hv/devices/pic/masked.c" "$here/../../hv/vcpu/pic_mask_io.c" "$here/firmware_pic_mask.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
