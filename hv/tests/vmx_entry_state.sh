#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CXX:-g++} -std=c++20 -Wall -Wextra -Werror -O1 -g -fno-pie -no-pie -fno-exceptions -fno-rtti \
    -fsanitize=address,undefined -fno-sanitize-recover=all -ffunction-sections -fdata-sections -Wl,--gc-sections \
    -Iinclude -Ihvpp hvpp/tests/vmx_entry_state.cpp hvpp/hv/vmx/vp.cpp hvpp/hv/vmx/session.cpp -o "$tmp/test"
ASAN_OPTIONS=${ASAN_OPTIONS:-detect_leaks=0} "$tmp/test"
echo 'VMX entry: event publication, register rollback, atomic capture and quarantine PASS'
