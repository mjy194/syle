#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined \
 -I"$here/.." "$here/../../hvpp/vm/external_irq.cpp" "$here/../../hvpp/vm/irq/vtimer.cpp" \
 "$here/../../hvpp/vm/irq/firmware_timer_irq_session.cpp" "$here/../../hvpp/vm/irq/virq.cpp" "$here/../../hvpp/vm/irq/vlapic.cpp" \
 "$here/firmware_timer_irq_delivery.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -ffreestanding -fno-builtin -I"$here/.." \
 -c "$here/../../hvpp/vm/irq/firmware_timer_irq_session.cpp" -o "$tmp/model.o"
