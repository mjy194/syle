#!/bin/sh
# Host-only diagnostic models. No VMX execution.
set -eu
cd "$(dirname "$0")/../.."
build=$(mktemp -d)
trap 'rm -rf "$build"' EXIT HUP INT TERM
model() {
    name=$1
    shift
    ${CC:-cc} -std=c11 -Wall -Wextra -Werror -fsanitize=address,undefined \
        -fno-sanitize-recover=all "krnl/tests/$name.c" "$@" -o "$build/$name"
    "$build/$name"
}
for capacity in '' '-DSYLE_HOST_CPU_COUNT=4' '-DSYLE_HOST_CPU_COUNT=8'; do
    model smp_acpi $capacity experiments/smp/smp_acpi.c
done
model smp_vmx -DSMP_VMX_POLICY_ONLY experiments/smp/smp_vmx.c
model smp_guest
model shootdown experiments/smp/shootdown.c
