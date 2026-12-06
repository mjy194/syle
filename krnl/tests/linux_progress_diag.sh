#!/bin/sh
# Host only; no VM execution.
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined -Ikrnl -Ihv hv/linux_progress_diag.c hvpp/vm/devices/pit/channel0.cpp krnl/host-tests/linux_progress_diag.c -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
