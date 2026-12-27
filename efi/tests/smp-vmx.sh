#!/usr/bin/env bash
set -euo pipefail
. "$(dirname "$0")/smp-common.sh"
smp_check smp-vmx 'SMP.N20_BLOCKED CPUID_VMX0' 'SMP\.N20_PASS|PANIC'
echo 'PASS N20 build and TCG capability rejection. Two-CPU VMX requires KVM.'
