#!/bin/sh
set -eu
cd "$(dirname "$0")"
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined firmware_lifecycle.c -o "$build/test"
ASAN_OPTIONS=detect_leaks=0 "$build/test"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -DSYLE_NESTED_VMX firmware_multi.c -o "$build/manager"
# Each pair specifies the menu and the number of slots in the runtime reply.
for profile in 01 11 22 32 33; do
    ASAN_OPTIONS=detect_leaks=0 "$build/manager" "$profile"
done
${CC:-cc} -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined firmware_multi.c -o "$build/ordinary"
ASAN_OPTIONS=detect_leaks=0 "$build/ordinary" 33
