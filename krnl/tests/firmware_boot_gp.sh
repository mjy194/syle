#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
sh "$here/../../hv/tests/gp_event.sh"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cc -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined "$here/firmware_boot_gp.c" "$here/../../hv/runtime/firmware_gp_policy.c" "$here/../../hv/vcpu/gp_event.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
cc -std=c11 -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only -mno-red-zone -I"$here/.." -c "$here/../../hv/runtime/firmware_gp_policy.c" -o "$tmp/gp.o"

cc -std=c11 -Wall -Wextra -Werror -ffreestanding -mgeneral-regs-only -mno-red-zone -c "$here/../../hv/vcpu/gp_event.c" -o "$tmp/gp-event.o"
