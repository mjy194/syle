#!/usr/bin/env bash
set -euo pipefail
. "$(dirname "$0")/smp-common.sh"
smp_check smp-ipi 'SMP.N19_PASS actual_fixed_IPI=4 EOI_before_ACK=1 HLT_idle=1 parked=1' 'PANIC'
echo 'PASS N19 two emulated CPUs fixed IPI/ISR/EOI/mailbox. KVM separate.'
