#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    "$root/hv/core/instance.c" "$root/hv/guest_control.c" \
    "$root/hv/tests/instance.c" -o "$build/instance"
ASAN_OPTIONS=detect_leaks=0 "$build/instance"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined \
    "$root/hv/core/instance.c" "$root/hv/guest_control.c" \
    "$root/hv/tests/management_resources.c" -o "$build/management"
ASAN_OPTIONS=detect_leaks=0 "$build/management"
