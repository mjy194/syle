#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -DLVB_HOST_TEST -fsanitize=undefined \
 "$root/hv/linux_vcpu_backend.c" "$root/hv/tests/backend_capture.c" -o "$tmp/test"
"$tmp/test"
