#!/usr/bin/env bash
set -euo pipefail

# Usage: read_baremetal_log.sh [--failure] [/dev/sda] [output.log]
# --failure reads the same machine's pending EFI record or the last file
# recovered by the Syle loader on this disk.
failure=false
if [[ ${1:-} == --failure ]]; then failure=true; shift; fi
DEV="${1:-/dev/sda}"
OUT="${2:-}"
ESP="${DEV}1"

mnt="$(lsblk -no MOUNTPOINT "$ESP" 2>/dev/null | head -n 1 || true)"
mounted_by_us=false
if [[ -z "$mnt" ]]; then
    if command -v udisksctl >/dev/null 2>&1; then
        udisksctl mount -b "$ESP" --no-user-interaction >/dev/null
        mnt="$(lsblk -no MOUNTPOINT "$ESP" 2>/dev/null | head -n 1 || true)"
        mounted_by_us=true
    else
        echo "ERROR: $ESP 未挂载且无 udisksctl" >&2
        exit 1
    fi
fi
cleanup() {
    if "$mounted_by_us"; then
        udisksctl unmount -b "$ESP" --no-user-interaction >/dev/null 2>&1 || true
    fi
}
trap cleanup EXIT

LOGFILE="$mnt/syle/boot.log"
skip=0
if "$failure"; then
    partuuid=$(lsblk -ndo PARTUUID "$ESP")
    pending="/sys/firmware/efi/efivars/SyleLastFailure-${partuuid,,}"
    if [[ -n "$partuuid" && -e "$pending" ]]; then
        LOGFILE="$pending"
        skip=4  # efivarfs attributes precede the variable payload
    else
        LOGFILE="$mnt/syle/boot-failed.log"
    fi
fi
[[ -f "$LOGFILE" ]] || { echo "ERROR: 找不到 $LOGFILE" >&2; exit 1; }

python3 - "$LOGFILE" "$OUT" "$skip" <<'EOF'
import struct, sys

path, out = sys.argv[1], sys.argv[2]
data = open(path, "rb").read()[int(sys.argv[3]):]
if data[:8] != b"SYLELOG1":
    sys.exit(f"No SYLELOG1 log written yet in {path} (magic={data[:8]!r})")
length, seq = struct.unpack_from("<II", data, 8)
length = min(length, len(data) - 16)
text = data[16:16 + length].decode("latin1", errors="replace")
if out:
    with open(out, "w", encoding="utf-8") as wf:
        wf.write(text)
    print(f"Saved {length} bytes (seq={seq}) to {out}")
else:
    print(f"=== SYLE BARE-METAL LOG (seq={seq}, {length} bytes) ===")
    sys.stdout.write(text)
    if not text.endswith("\n"):
        sys.stdout.write("\n")
EOF
