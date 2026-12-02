#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 "$here/../../hv/firmware_cpu_profile.c" "$here/../../hv/firmware_active_cpu.c" "$here/../../hv/firmware_active_cpu_de.c" "$here/../../hv/firmware_active_cpu_tsc.c" "$here/firmware_active_cpu_tsc.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
