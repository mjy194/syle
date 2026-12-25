#!/usr/bin/env bash
set -euo pipefail
cd "$(dirname "$0")/.."
mkdir -p build
cc -g -Wall -Wextra -Werror -fsanitize=address,undefined ../krnl/tests/smp_acpi.c ../krnl/cpu/smp_acpi.c -o build/smp-acpi-test
ASAN_OPTIONS=detect_leaks=0 build/smp-acpi-test
cc -g -Wall -Wextra -Werror -mgeneral-regs-only -no-pie -fsanitize=address,undefined -c ../krnl/tests/smp_bootstrap.c -o build/smp-bootstrap-test.o
c++ -g -Wall -Wextra -Werror -mgeneral-regs-only -no-pie -fsanitize=address,undefined ../krnl/cpu/smp_cpu.cpp ../krnl/cpu/smp_entry.S build/smp-bootstrap-test.o -o build/smp-bootstrap-test
ASAN_OPTIONS=detect_leaks=0 build/smp-bootstrap-test
make -f ../experiments/efi-make/Makefile smp-ipi
set +e
QEMU_CPUS=2 ESP_DIR=build/smp-ipi-esp timeout 90 scripts/run.sh smoke >build/smp-ipi-tcg.log 2>&1
status=$?
set -e
[[ $status == 33 ]]
grep -q 'SMP.N19_PASS actual_fixed_IPI=4 EOI_before_ACK=1 HLT_idle=1 parked=1' build/smp-ipi-tcg.log
! grep -q 'PANIC' build/smp-ipi-tcg.log
echo 'PASS N19 two actual emulated CPUs fixed IPI/ISR/EOI/mailbox; KVM separate'
