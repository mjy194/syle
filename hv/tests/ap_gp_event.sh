#!/bin/sh
set -eu
syle_test_root=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
here=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
${CXX:-c++} -std=c++20 -Wall -Wextra -Werror -fsanitize=undefined -c "$here/../../hvpp/support/compact_trace.cpp" -o "$build/compact.o"
for flags in "" "-DSYLE_DEBUG_L1_PF"; do
python3 "$syle_test_root/tools/host_cc.py" $flags -DSYLE_AP_NATIVE_ENTRY -std=c11 -Wall -Wextra -Werror -fsanitize=undefined \
 -ffunction-sections -fdata-sections -Wl,--gc-sections -fno-sanitize-recover=undefined -I"$build" "$here/ap_gp_event.c" \
 "$here/../../hvpp/vm/vcpu/events.cpp" "$here/../../hvpp/vm/vcpu/lapic.cpp" "$here/../../hvpp/vm/vcpu/state.cpp" "$here/../../hvpp/hv/hvcpu.cpp" "$here/../../hvpp/vm/ap_entry_adapter.cpp" "$here/../../hvpp/vm/ap_runtime.cpp" "$here/../../hvpp/support/diag.cpp" "$build/compact.o" -o "$build/test"
"$build/test"
done
