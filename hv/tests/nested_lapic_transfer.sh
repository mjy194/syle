#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
    -fno-sanitize-recover=undefined -I"$build" "$here/nested_lapic_transfer.c" \
    "$here/../../hvpp/vm/vcpu/lapic.cpp" "$here/../../hvpp/vm/l2_event_adapter.cpp" -o "$build/test"
"$build/test"
