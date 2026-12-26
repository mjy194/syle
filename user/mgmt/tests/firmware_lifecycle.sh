#!/bin/sh
set -eu
cd "$(dirname "$0")"
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined firmware_lifecycle.c -o "$build/test"
ASAN_OPTIONS=detect_leaks=0 "$build/test"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined firmware_multi.c -o "$build/multi"
ASAN_OPTIONS=detect_leaks=0 "$build/multi"
