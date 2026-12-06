#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined "$here/../host_pointer.c" "$here/host_pointer.c" -o "$tmp/test"
"$tmp/test"
python3 "$here/../../tools/host_cc.py" -std=c11 -ffunction-sections -fdata-sections -Wl,--gc-sections -Wall -Wextra -Werror -fsanitize=undefined \
 "$here/firmware_windows_ps2.c" "$here/../../hvpp/vm/devices/ps2_runtime.cpp" -o "$tmp/ps2"
"$tmp/ps2"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined "$here/../../hv/tests/ps2_aux.c" -o "$tmp/aux"
"$tmp/aux"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined "$here/../../hv/tests/ps2_poll.c" -o "$tmp/poll"
"$tmp/poll"
