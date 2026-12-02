#!/bin/sh
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
cmake_bin=${CMAKE:-cmake}
"$cmake_bin" -S "$root/cmake/tests" -B "$build" -G Ninja
"$cmake_bin" --build "$build" --target cxx_probe
"$build/cxx_probe"

if "$cmake_bin" --build "$build" --target dynamic_init >"$build/rejected.log" 2>&1; then
    printf '%s\n' 'FAIL: uncalled global initialization was accepted' >&2
    exit 1
fi
if ! grep -q 'initialization/termination' "$build/rejected.log"; then
    cat "$build/rejected.log" >&2
    exit 1
fi
printf '%s\n' 'PASS C++20 freestanding C ABI, RAII, placement construction, atomics, static ELF closure and constructor rejection'
