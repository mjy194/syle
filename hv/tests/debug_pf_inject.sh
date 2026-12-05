#!/bin/sh
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 "$syle_test_root/tools/host_cc.py" -std=gnu11 -Wall -Wextra -Werror -fsanitize=undefined \
 -fno-sanitize-recover=undefined "$here/debug_pf_inject.c" "$here/../../hvpp/vm/vcpu/ext/debug_pf.cpp" "$here/../../hvpp/vm/vcpu/events.cpp" "$here/../../hvpp/vm/vcpu/lapic.cpp" -o "$build/test"
"$build/test"
