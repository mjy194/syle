#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -O1 -g -Wall -Wextra -Werror -fsanitize=address,undefined "$here/firmware_display.c" "$here/../../hvpp/vm/devices/firmware_display.cpp" -o "$build/test"
ASAN_OPTIONS=detect_leaks=0 "$build/test"
ASAN_OPTIONS=detect_leaks=0 "$build/test" 800 600
ASAN_OPTIONS=detect_leaks=0 "$build/test" 1366 720
ASAN_OPTIONS=detect_leaks=0 "$build/test" 600 800
