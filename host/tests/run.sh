#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined \
    "$here/session.c" "$here/../common/vmx_session.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
