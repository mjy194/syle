#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
    "$root/hvpp/hv/hv.cpp" \
    "$root/hvpp/hv/passthrough.cpp" \
    "$root/hvpp/hv/vmx/ept.cpp" \
    "$root/hvpp/hv/vmx/vmx_backend.cpp" \
    "$root/hvpp/hv/svm/svm_backend.cpp" \
    "$root/hvpp/tests/hv_multi_vendor.cpp" \
    -o "$tmp/test"
"$tmp/test"
