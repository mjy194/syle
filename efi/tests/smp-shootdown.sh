#!/usr/bin/env bash
set -euo pipefail
. "$(dirname "$0")/smp-common.sh"
smp_check smp-shootdown 'SMP.N20_BLOCKED CPUID_VMX0' 'SMP\.N22_PASS|PANIC'
echo 'PASS N22 build and TCG capability rejection. Two-CPU VMX requires KVM.'
