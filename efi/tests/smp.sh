#!/usr/bin/env bash
set -euo pipefail
. "$(dirname "$0")/smp-common.sh"
smp_check smp 'SMP.N18_PASS actual_AP=1 mailbox=3 parked=1' 'PANIC'
echo 'PASS N18 two emulated CPUs INIT/SIPI/mailbox. KVM separate.'
