#!/bin/sh
set -eu
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 "$(dirname -- "$0")/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -I"$here/.." -g -fsanitize=address,undefined "$here/../../hvpp/vm/devices/firmware_piix_pm.cpp" "$here/../../hvpp/vm/devices/firmware_cpuhp_absent.cpp" "$here/../../hvpp/vm/devices/firmware_port92.cpp" "$here/../../hvpp/vm/devices/firmware_pmtimer.cpp" "$here/../../hvpp/vm/devices/firmware_pci_probe.cpp" "$here/firmware_piix_pm.c" -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -ffreestanding -fno-builtin -fno-exceptions -fno-rtti -c "$here/../../hvpp/vm/devices/firmware_piix_pm.cpp" -o "$tmp/model.o"
platform="$here/../../hv"
python3 "$(dirname -- "$0")/../../tools/host_cc.py" -std=c11 -Wall -Wextra -Werror -DTEST_PM_FULL -I"$platform" -I"$here/.." "$here/../../hvpp/vm/devices/firmware_piix_pm.cpp" "$here/../../hvpp/vm/devices/firmware_cpuhp_absent.cpp" "$here/../../hvpp/vm/devices/firmware_port92.cpp" "$here/../../hvpp/vm/devices/firmware_pmtimer.cpp" "$here/../../hvpp/vm/devices/firmware_pci_probe.cpp" "$here/firmware_piix_pm.c" -o "$tmp/windows"
"$tmp/windows"
