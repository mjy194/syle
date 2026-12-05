#!/bin/sh
set -eu
cd "$(dirname "$0")/../.."
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT HUP INT TERM
python3 tools/host_cc.py -std=c11 -Wall -Wextra -Werror -g -fsanitize=address,undefined krnl/host-tests/firmware_low_vector_deadline.c hv/firmware_timer_stage.c hv/firmware_timer_session.c hvpp/vm/vcpu/lapic_timer.cpp hv/linux_host_clock.c -o "$tmp/test"
ASAN_OPTIONS=detect_leaks=0 "$tmp/test"
