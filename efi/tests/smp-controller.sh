#!/usr/bin/env bash
set -euo pipefail
. "$(dirname "$0")/smp-common.sh"
smp_check smp-controller 'SMP.N20_BLOCKED CPUID_VMX0' 'SMP\.N23_PASS|PANIC'
echo 'PASS N23 build and TCG capability rejection. Two-CPU VMX requires KVM.'
