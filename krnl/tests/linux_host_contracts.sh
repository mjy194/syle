#!/bin/sh
# Compatibility entry for the host-only CTest suite. No firmware or VM needed.
set -eu
root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "${tmp:?}"' EXIT HUP INT TERM
cmake -S "$root" -B "$tmp" -G Ninja -DSYLE_BUILD_EFI=OFF -DBUILD_TESTING=ON
ctest --test-dir "$tmp" --no-tests=error -L '^host$' -V "$@"
