#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined "$here/../host_pointer.c" "$here/host_pointer.c" -o "$tmp/test"
"$tmp/test"
python3 "$here/../../tools/extract_firmware_adapter.py" ps2 "$tmp/firmware_ps2_test.inc"
${CC:-cc} -I"$tmp" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined "$here/firmware_windows_ps2.c" -o "$tmp/ps2"
"$tmp/ps2"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined "$here/../../hv/tests/ps2_aux.c" -o "$tmp/aux"
"$tmp/aux"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined "$here/../../hv/tests/ps2_poll.c" -o "$tmp/poll"
"$tmp/poll"
