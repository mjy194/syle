#!/usr/bin/env bash
set -euo pipefail
bash "$(dirname "$0")/simple_guest_payload.sh" simple
echo 'SKIP simple-guest ESP and host model tests retired with the legacy guest loader. See docs/TESTING.md.' >&2
exit 77
