#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
for capacity in '' '-DSYLE_HOST_SMP' '-DSYLE_HOST_CPU_COUNT=8'; do
    ${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
        -fno-sanitize-recover=undefined $capacity "$here/host_smp_topology.c" \
        "$here/../host_smp_topology.c" -o "$build/service"
    "$build/service"
    ${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
        -fno-sanitize-recover=undefined $capacity "$here/smp_acpi.c" \
        "$here/../smp_acpi.c" -o "$build/parser"
    "$build/parser"
done
