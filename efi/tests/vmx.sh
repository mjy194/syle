#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
. ./tests/build.sh
syle_build efi_vmx
c++ -std=c++20 -I../include -g -Wall -Wextra -Werror -fsanitize=address,undefined -DSYLE_MTRR_POLICY_ONLY -DSYLE_VMX_PROBE_POLICY_ONLY \
    ../hvpp/hv/vmx/vmx_probe.cpp ../hvpp/hv/vmx/mtrr_memory.cpp ../hvpp/tests/vmx_mtrr_probe.cpp -o "$SYLE_BUILD_DIR/vmx-policy-test"
ASAN_OPTIONS=detect_leaks=0 "$SYLE_BUILD_DIR/vmx-policy-test"
log="$SYLE_BUILD_DIR/vmx-tcg.log"
set +e
OVMF_VARS_RUNTIME="$SYLE_BUILD_DIR/vars-vmx.fd" ESP_DIR="$SYLE_BUILD_DIR/vmx-esp" \
    timeout 90 scripts/run.sh smoke > "$log" 2>&1
status=$?
set -e
[[ $status == 33 ]]
grep -q 'VMX.UNAVAILABLE CPUID.VMX=0' "$log"
grep -q 'STAGE0.SMOKE_PASS' "$log"
if grep -q 'VMX.ROOT_ENTERED\|VMX.ROOT_ROUNDTRIP_PASS\|PANIC' "$log"; then exit 1; fi
echo 'PASS: policy cases and TCG unavailable path only; VMX instructions NOT tested'
