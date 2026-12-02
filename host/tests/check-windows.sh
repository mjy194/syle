#!/bin/sh
# Cross-compilation checks only; use the vcxproj with WDK for a loadable driver.
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cc=${WINDOWS_CC:-x86_64-w64-mingw32-gcc}
ddk=${MINGW_DDK_INCLUDE:-/usr/x86_64-w64-mingw32/include/ddk}
"$cc" -D_WIN32_WINNT=0x0a00 -I"$ddk" -Wall -Wextra -Werror \
    -c "$here/../windows/driver.c" -o "$tmp/driver.o"
"$cc" -Wall -Wextra -Werror -c "$here/../common/vmx_session.c" -o "$tmp/session.o"
"$cc" -Wall -Wextra -Werror "$here/../windows/ctl.c" -o "$tmp/syle-hostctl.exe"
llvm-ml --m64 /c "/Fo$tmp/vmx.obj" "$here/../windows/vmx.asm"
echo 'Windows C, control client and MASM cross-compilation PASS (not a WDK link/runtime test)'
