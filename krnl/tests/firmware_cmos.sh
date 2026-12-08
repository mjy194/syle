#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined -DLRTC_FIRMWARE_COLD_BOOT "$here/../../hvpp/vm/devices/firmware_cmos.cpp" "$here/../../hvpp/vm/devices/firmware_cmos_memory.cpp" "$here/../../hvpp/vm/vmem/firmware_layout.cpp" "$here/../../hvpp/vm/devices/rtc.cpp" "$here/firmware_cmos.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
cat > "$tmp/default.c" <<'SRC'
#include "linux_rtc.h"
#include <assert.h>
static bool wr(void*p,uint32_t f,uint64_t v){(void)p;(void)f;(void)v;return true;}
int main(void){struct lrtc_state s={0};uint64_t g[15]={15};g[3]=0x70;assert(lrtc_io(&s,g,0x1000,0,30,0x700000,1,0,0,wr));g[3]=0x71;assert(!lrtc_io(&s,g,0x1001,0,30,0x710008,1,0,0,wr));}
SRC
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -I"$here/../../hv" "$tmp/default.c" "$here/../../hvpp/vm/devices/rtc.cpp" -o "$tmp/default"
"$tmp/default"
${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -ffreestanding -fno-builtin -c "$here/../../hvpp/vm/devices/firmware_cmos.cpp" -o "$tmp/model.o"
