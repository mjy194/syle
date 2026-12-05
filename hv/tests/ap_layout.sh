#!/bin/sh
set -eu
repo=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
cat >"$tmp/probe" <<'EOF'
#include "hv/core/firmware_ap.h"
#include <stddef.h>
#include <stdio.h>
#define FIELD(x) printf("%zu ", offsetof(struct firmware_ap_cpu, x))
int main(void) {
    printf("%zu ", sizeof(struct firmware_ap_cpu));
    FIELD(win_msrs); FIELD(win_tsc); FIELD(tsc_adjustment); FIELD(spin_rip); FIELD(spin_retry);
    FIELD(pm1_read_seen); FIELD(timer); FIELD(pause_until); FIELD(tsc_sequence); FIELD(exit_fields);
    FIELD(exit_cached); FIELD(initialized); FIELD(execution); FIELD(execution.native);
    printf("%zu\n", sizeof(((struct firmware_ap_cpu *)0)->exit_fields) / sizeof(uint64_t));
    return 0;
}
EOF
for lang in c c++; do
    case "$lang" in c) compiler=${CC:-cc}; standard=c11;; c++) compiler=${CXX:-c++}; standard=c++20;; esac
    for flags in "" "-DSYLE_GUEST_SMP" "-DSYLE_GUEST_SMP -DSYLE_RUNTIME_SMP" \
        "-DSYLE_GUEST_SMP -DSYLE_WINDOWS_GUEST -DSYLE_WINDOWS_RAM_4G -DSYLE_HOST_PARALLEL" \
        "-DSYLE_GUEST_SMP -DSYLE_RUNTIME_SMP -DSYLE_HOST_PARALLEL -DSYLE_NESTED_VMX"; do
        $compiler -std="$standard" -I"$repo" -x "$lang" $flags "$tmp/probe" -o "$tmp/layout"
        "$tmp/layout"
    done
done >"$tmp/results"
test "$(wc -l <"$tmp/results")" -eq 10
test "$(sort -u "$tmp/results" | wc -l)" -eq 1
echo "AP layout: all C/C++20 profile probes agree (size, offsets, snapshot count): $(head -n1 "$tmp/results")"
