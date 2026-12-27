#!/usr/bin/env bash
# Check the standalone ELF layout without the retired simple-guest kernel.
set -euo pipefail
cd "$(dirname "$0")/.."
. ./tests/build.sh
sample=${1:?expected simple or uart}
case $sample in simple|uart) ;; *) exit 2 ;; esac
syle_build "$sample-guest-payload"
LC_ALL=C readelf -lW "$SYLE_BUILD_DIR/$sample-guest.elf" | awk '
    /^Elf file type is EXEC / { executable = 1 }
    /^Entry point / { entry = ($3 == "0x10000") }
    $1 == "LOAD" {
        flags = ""
        for (i = 7; i < NF; ++i) flags = flags $i
        perm[++loads] = flags
        if (loads == 1 && $3 ~ /^0x0*10000$/) text = 1
    }
    $1 == "GNU_STACK" { stack = ($7 == "RW" && NF == 8) }
    END {
        if (!executable || !entry || !text || loads != 3 || perm[1] != "RE" ||
            perm[2] != "R" || perm[3] != "RW" || !stack) {
            print "Invalid standalone guest ELF layout" > "/dev/stderr"
            exit 1
        }
    }'
echo "PASS $sample standalone guest ELF entry, segment permissions and non-executable stack"
