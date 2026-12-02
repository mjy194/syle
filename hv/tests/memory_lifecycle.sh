#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
profile=${SYLE_MEMORY_TEST_PROFILE:-native}
defines=
if [ "$profile" = windows ]; then defines=-DSYLE_M2_WINDOWS; fi
${CC:-cc} $defines -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 -c "$here/../firmware_memory.c" -o "$tmp/memory.o"
${CC:-cc} $defines -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 -c "$here/../firmware_layout.c" -o "$tmp/layout.o"
${CXX:-c++} $defines -std=c++20 -fno-exceptions -fno-rtti \
 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 "$here/../mem/firmware.cpp" "$here/memory_lifecycle.cpp" "$tmp/memory.o" "$tmp/layout.o" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CXX:-c++} $defines -std=c++20 -ffreestanding -fno-exceptions -fno-rtti \
 -fno-stack-protector -fno-unwind-tables -fno-asynchronous-unwind-tables \
 -fno-builtin -Wall -Wextra -Werror -Os -c "$here/../mem/firmware.cpp" -o "$tmp/owner.o"
if nm -u "$tmp/owner.o" | rg '__cxa|_Unwind|__gxx|_Znwm'; then
 echo 'unexpected C++ runtime dependency' >&2
 exit 1
fi
if nm "$tmp/owner.o" | rg '_GLOBAL__sub_I|__static_initialization'; then
 echo 'unexpected dynamic global initializer' >&2
 exit 1
fi
