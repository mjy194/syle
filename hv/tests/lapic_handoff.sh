#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
    -fno-sanitize-recover=undefined "$here/lapic_handoff.c" \
    "$here/../vcpu/lapic_handoff.c" "$here/../guest_apic.c" \
    "$here/../lapic.c" "$here/../lapic_timer.c" -o "$build/test"
"$build/test"
