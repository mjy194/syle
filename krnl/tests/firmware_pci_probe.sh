#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined "$here/../../hv/firmware_pci_probe.c" "$here/firmware_pci_probe.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"

${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined \
 -DFPI_HOSTBRIDGE_READONLY_CONFIG -DFPI_HOSTBRIDGE_ENUM_NO_RESOURCES \
 "$here/../../hv/firmware_pci_probe.c" "$here/../../hv/tests/pci_discovery.c" -o "$tmp/discovery"
ASAN_OPTIONS=detect_leaks=0 "$tmp/discovery"
