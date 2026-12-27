#!/usr/bin/env bash
set -euo pipefail
. "$(dirname "$0")/smp-common.sh"
smp_check smp-kick 'SMP.N20_BLOCKED CPUID_VMX0' 'SMP\.N24_PASS|PANIC'
echo 'PASS N24 build and TCG capability rejection. Two-CPU VMX requires KVM.'
