#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
root=$(CDPATH= cd -- "$here/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
cc -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined -DSYLE_M2_NESTED -c     "$root/hvpp/hv/vmx/nested/nested_vmx.c" -o "$tmp/nested_vmx.o"
cc -std=gnu11 -Wall -Wextra -Werror -fsanitize=address,undefined -DSYLE_M2_NESTED -c     "$root/hvpp/hv/vmx/nested/vmx_nested_engine.c" -o "$tmp/vmx_nested_engine.o"
c++ -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined     "$root/hvpp/hv/hv.cpp"     "$root/hvpp/hv/passthrough.cpp"     "$root/hvpp/hv/vmx/ept.cpp"     "$root/hvpp/hv/vmx/vmx_backend.cpp"     "$root/hvpp/hv/svm/svm_backend.cpp"     "$root/hvpp/vm/exit_dispatch.cpp"     "$tmp/nested_vmx.o"     "$tmp/vmx_nested_engine.o"     "$root/hvpp/tests/hv_multi_vendor.cpp"     -o "$tmp/test"
"$tmp/test"
