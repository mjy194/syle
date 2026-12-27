#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
for capacity in '' '-DSYLE_HOST_CPU_COUNT=4' '-DSYLE_HOST_CPU_COUNT=8'; do
    ${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=address,undefined \
        -fno-sanitize-recover=all $capacity "$here/host_smp_topology.cpp" -o "$build/service"
    "$build/service"
done
