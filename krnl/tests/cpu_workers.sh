#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
${CXX:-c++} -std=c++20 -O2 -DSYLE_HOST_SMP -DSYLE_HOST_CPU_COUNT=3 -pthread -no-pie \
    -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    -DSYLE_KERNEL -I../include -I../hvpp -ffunction-sections -fdata-sections -Wl,--gc-sections \
    tests/cpu_workers.cpp cpu/workers.cpp hv_host_smp.cpp -o "$tmp/test"
for mode in poll ipi; do timeout 20 "$tmp/test" "$mode"; done
echo 'SMP workers: Host Glue, peer calls, timeout receipts, INVEPT, IPI cancellation and park PASS'
