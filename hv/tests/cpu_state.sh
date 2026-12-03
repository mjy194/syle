#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
for profile in "" "-DSYLE_M2_WINDOWS"; do
 python3 "$root/tools/host_cc.py" $profile -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  "$root/hvpp/tests/cpu_state.cpp" "$root/hvpp/vm/vcpu/cpu_state.cpp" "$root/hvpp/hv/hvcpu.cpp" -o "$tmp/test"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
 python3 "$root/tools/host_cc.py" $profile -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
  "$root/hvpp/tests/cpu_architecture.cpp" "$root/hvpp/vm/vcpu/cpu_state.cpp" "$root/hvpp/hv/hvcpu.cpp" -o "$tmp/architecture"
 ASAN_OPTIONS=detect_leaks=0 "$tmp/architecture"
done
