#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
${CXX:-c++} -std=c++20 -O2 -DSYLE_HOST_SMP -DSYLE_HOST_CPU_COUNT=3 -pthread -no-pie \
    -Wall -Wextra -Werror -fsanitize=address,undefined -fno-sanitize-recover=all \
    tests/cpu_workers.cpp cpu/workers.cpp -o "$tmp/test"
for mode in poll ipi; do timeout 20 "$tmp/test" "$mode"; done
echo 'SMP workers: concurrent APs, pending ownership, IPI cancellation, fault and park PASS'
