#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d); trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$here/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -O1 -g -fsanitize=address,undefined "$here/../../hvpp/vm/irq/firmware_irq_receipt.cpp" "$here/../../hvpp/vm/irq/firmware_irq_native_evidence.cpp" "$here/firmware_irq_native_evidence.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CXX:-c++} -std=c++20 -fno-exceptions -fno-rtti -Wall -Wextra -Werror -ffreestanding -fno-builtin -c "$here/../../hvpp/vm/irq/firmware_irq_native_evidence.cpp" -o "$tmp/evidence.o"
