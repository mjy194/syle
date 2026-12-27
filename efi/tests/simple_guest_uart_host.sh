#!/usr/bin/env bash
set -euo pipefail
bash "$(dirname "$0")/simple_guest_payload.sh" uart
echo 'SKIP simple-guest-uart ESP and host model tests retired with the legacy UART. See hvpp/docs/cmake-guest.md.' >&2
exit 77
