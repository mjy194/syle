#!/usr/bin/env bash
set -euo pipefail
. "$(dirname "$0")/smp-common.sh"
smp_check smp-guest 'SMP.N20_BLOCKED CPUID_VMX0' 'SMP\.N21_PASS|PANIC'
echo 'PASS N21 build and TCG capability rejection. Two-CPU VMX requires KVM.'
