#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
test_bin=$(mktemp "${TMPDIR:-/tmp}/syle-host-mem.XXXXXXXX")
trap 'rm -f -- "${test_bin:?}"' EXIT
${CXX:-c++} -std=c++20 -O2 -DSYLE_KERNEL -DSYLE_MULTI_VM -I../include -I../hvpp \
    -Wall -Wextra -Werror -no-pie -fsanitize=address,undefined -fno-sanitize-recover=all \
    -ffunction-sections -fdata-sections -Wl,--gc-sections \
    tests/host_mem_domains.cpp hv_host_mem.cpp -o "$test_bin"
"$test_bin"
