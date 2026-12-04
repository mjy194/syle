#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
cc=${CC:-cc}
"$cc" -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
  "$root/hvpp/vm/vcpu/guest_apic.c" "$root/hv/lapic.c" "$root/hv/lapic_timer.c" \
  "$root/krnl/tests/guest_apic.c" -o "$build/test"
"$build/test"
"$cc" -std=c11 -Wall -Wextra -Werror -ffreestanding -mno-red-zone \
  -c "$root/hvpp/vm/vcpu/guest_apic.c" -o "$build/model.o"
