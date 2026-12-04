#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
${CC:-cc} -std=c11 -Wall -Wextra -Werror -I"$here/.." -g -fsanitize=address,undefined "$here/../../hvpp/vm/devices/firmware_piix_pm.c" "$here/../../hv/firmware_cpuhp_absent.c" "$here/../../hv/firmware_port92.c" "$here/../../hv/firmware_pmtimer.c" "$here/../../hv/firmware_pci_probe.c" "$here/firmware_piix_pm.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -ffreestanding -fno-builtin -c "$here/../../hvpp/vm/devices/firmware_piix_pm.c" -o "$tmp/model.o"
platform="$here/../../hv"
${CC:-cc} -std=c11 -Wall -Wextra -Werror -DTEST_PM_FULL -I"$platform" -I"$here/.." "$here/../../hvpp/vm/devices/firmware_piix_pm.c" "$here/../../hv/firmware_cpuhp_absent.c" "$here/../../hv/firmware_port92.c" "$platform/firmware_pmtimer.c" "$here/../../hv/firmware_pci_probe.c" "$here/firmware_piix_pm.c" -o "$tmp/windows"
"$tmp/windows"
