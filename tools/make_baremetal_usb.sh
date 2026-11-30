#!/usr/bin/env bash
set -euo pipefail

# Safely provision a USB flash drive for bare-metal Syle + Windows 11 boot.
# NEVER touches NVMe or non-USB disks.
#
# Usage:
#   sudo ./tools/make_baremetal_usb.sh /dev/sda
#   sudo ./tools/make_baremetal_usb.sh /dev/sda --esp-only   # fast kernel/EFI update only

usage() {
    echo "Usage: sudo $0 /dev/sdX [--esp-only] [--build DIR] [--qcow2 FILE]" >&2
    exit 2
}

[[ $# -ge 1 ]] || usage
DEV="$1"
shift

ESP_ONLY=false
REPO="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
BUILD_DIR="$REPO/efi/build/baremetal-dual-w11"
QCOW2="/home/javion/vms/syle-persistent/w11-saved.qcow2"
SEED="$REPO/efi/build/m2-run-v1/esp/syle/disk.img"

while [[ $# -gt 0 ]]; do
    case "$1" in
        --esp-only) ESP_ONLY=true; shift ;;
        --build) BUILD_DIR="$2"; shift 2 ;;
        --qcow2) QCOW2="$2"; shift 2 ;;
        *) usage ;;
    esac
done

if [[ $EUID -ne 0 ]] && ! "$ESP_ONLY"; then
    echo "ERROR: 全盘分区和写 raw 镜像需要 sudo 运行；仅更新内核可免 sudo 使用 --esp-only。" >&2
    exit 1
fi

# Hard safety guard: must be a whole USB block device, never NVMe or root disk.
if [[ "$DEV" == *nvme* ]] || [[ ! -b "$DEV" ]]; then
    echo "ERROR: 拒绝操作 $DEV（不是合法的块设备或为 NVMe）。" >&2
    exit 1
fi
TRAN="$(lsblk -dn -o TRAN "$DEV" 2>/dev/null | tr -d '[:space:]')"
TYPE="$(lsblk -dn -o TYPE "$DEV" 2>/dev/null | tr -d '[:space:]')"
if [[ "$TRAN" != "usb" || "$TYPE" != "disk" ]]; then
    echo "ERROR: 安全拦截：$DEV 不是 USB 整盘 (TRAN=$TRAN, TYPE=$TYPE)。" >&2
    exit 1
fi

BUILT="$BUILD_DIR/source/efi/build"
for f in "$BUILT/firmware-disk-BOOTX64.EFI" "$BUILT/krnl-firmware-disk.elf" "$BUILT/firmware-mgmt.elf" "$SEED"; do
    [[ -f "$f" ]] || { echo "ERROR: 缺少构建产物: $f" >&2; exit 1; }
done

copy_esp_files() {
    local esp_part="$1"
    local mnt=""
    local mounted_by_udisks=false
    local mounted_by_root=false

    mnt="$(lsblk -no MOUNTPOINT "$esp_part" 2>/dev/null | head -n 1 || true)"
    if [[ -z "$mnt" ]]; then
        if [[ $EUID -eq 0 ]]; then
            mnt="$(mktemp -d /tmp/syle-esp.XXXXXX)"
            mount "$esp_part" "$mnt"
            mounted_by_root=true
        elif command -v udisksctl >/dev/null 2>&1; then
            udisksctl mount -b "$esp_part" --no-user-interaction >/dev/null
            mnt="$(lsblk -no MOUNTPOINT "$esp_part" 2>/dev/null | head -n 1 || true)"
            mounted_by_udisks=true
        else
            echo "ERROR: $esp_part 未挂载且无 udisksctl，请先挂载或用 sudo 运行。" >&2
            exit 1
        fi
    fi
    [[ -n "$mnt" && -d "$mnt" ]] || { echo "ERROR: 无法挂载 $esp_part" >&2; exit 1; }

    cleanup_esp() {
        if "$mounted_by_root"; then
            umount "$mnt" 2>/dev/null || true
            rmdir "$mnt" 2>/dev/null || true
        elif "$mounted_by_udisks"; then
            udisksctl unmount -b "$esp_part" --no-user-interaction >/dev/null 2>&1 || true
        fi
    }
    trap cleanup_esp RETURN

    mkdir -p "$mnt/EFI/BOOT" "$mnt/syle"
    cp -f "$BUILT/firmware-disk-BOOTX64.EFI" "$mnt/EFI/BOOT/BOOTX64.EFI"
    cp -f "$BUILT/krnl-firmware-disk.elf" "$mnt/syle/krnl.elf"
    cp -f "$BUILT/firmware-mgmt.elf" "$mnt/syle/mgmt.elf"
    cp -f "$SEED" "$mnt/syle/disk.img"
    if [[ ! -f "$mnt/syle/boot.cfg" ]]; then
        printf 'default=normal\ntimeout=3\ntitle=Syle\nhost_cpus=auto\nrestart=guest\n' > "$mnt/syle/boot.cfg"
    fi
    # Preallocate contiguous 256 KiB syle/boot.log so bare-metal Syle can write
    # logs directly to its physical sectors and Linux can read it without sudo.
    rm -f "$mnt/syle/boot.log"
    dd if=/dev/zero of="$mnt/syle/boot.log" bs=512 count=512 status=none
    sync
    ls -lh "$mnt/EFI/BOOT/BOOTX64.EFI" "$mnt/syle/"
    cleanup_esp
    trap - RETURN
}

if "$ESP_ONLY"; then
    echo "[*] 仅更新 $DEV ESP 分区 (${DEV}1) 中的 Syle EFI 与内核..."
    [[ -b "${DEV}1" ]] || { echo "ERROR: 找不到 ${DEV}1" >&2; exit 1; }
    copy_esp_files "${DEV}1"
    echo "[OK] ESP 更新完成，可安全重启从 U 盘启动！"
    exit 0
fi

[[ -f "$QCOW2" ]] || { echo "ERROR: 找不到 Windows 11 镜像: $QCOW2" >&2; exit 1; }

if ! command -v mkfs.fat >/dev/null 2>&1; then
    echo "[*] 未找到 mkfs.fat，尝试安装 dosfstools..."
    pacman -S --needed --noconfirm dosfstools
fi

echo "[1/5] 卸载 $DEV 现有挂载并重建 GPT 分区表..."
for p in "${DEV}"*; do
    umount "$p" 2>/dev/null || true
done
sgdisk --zap-all "$DEV"
sgdisk -n 1:2048:+512M -t 1:ef00 -c 1:"SYLE-ESP" "$DEV"
sgdisk -n 2:0:0        -t 2:0700 -c 2:"SYLE-WIN11" "$DEV"
partprobe "$DEV"
udevadm settle || sleep 2

echo "[2/5] 格式化 ${DEV}1 为 FAT32 并写入 Syle 启动文件..."
mkfs.fat -F 32 -n SYLE-ESP "${DEV}1"
copy_esp_files "${DEV}1"

echo "[3/5] 在临时 overlay 上将 Windows 11 镜像安全缩小到 55 GiB（不修改原 qcow2）..."
OVERLAY="/tmp/syle-w11-shrink-$$.qcow2"
NBD="/dev/nbd0"
cleanup_nbd() {
    qemu-nbd -d "$NBD" 2>/dev/null || true
    rm -f "$OVERLAY"
}
trap cleanup_nbd EXIT

qemu-img create -f qcow2 -F qcow2 -b "$QCOW2" "$OVERLAY"
modprobe nbd max_part=8
qemu-nbd -d "$NBD" 2>/dev/null || true
qemu-nbd -c "$NBD" "$OVERLAY"
udevadm settle || sleep 2

# Shrink Windows C: partition (p3) to 50 GiB and drop trailing WinRE (p4)
ntfsresize -f -f -s 50G "${NBD}p3"
sgdisk -d 4 "$NBD" || true
# Recreate partition 3 starting at its original LBA (239616) with 52 GiB size
P3_START="$(sgdisk -i 3 "$NBD" | awk '/First sector:/ {print $3}')"
P3_GUID="$(sgdisk -i 3 "$NBD" | awk '/Partition unique GUID:/ {print $4}')"
sgdisk -d 3 "$NBD"
sgdisk -n "3:${P3_START}:+52G" -t 3:0700 -c 3:"Basic data partition" -u "3:${P3_GUID}" "$NBD"
sync
qemu-nbd -d "$NBD"

# Shrink virtual size of the overlay to 55 GiB and fix backup GPT at the new end
qemu-img resize --shrink "$OVERLAY" 55G
qemu-nbd -c "$NBD" "$OVERLAY"
udevadm settle || sleep 2
sgdisk -e "$NBD"
sync
qemu-nbd -d "$NBD"

echo "[4/5] 将 55 GiB Windows 11 raw 镜像写入 ${DEV}2 (SYLE-WIN11)..."
qemu-img convert -p -f qcow2 -O raw "$OVERLAY" "${DEV}2"
sync

echo "[5/5] 校验最终 U 盘分区表..."
sgdisk -p "$DEV"
lsblk -o NAME,SIZE,FSTYPE,PARTLABEL,MODEL "$DEV"
echo ""
echo "[OK] 裸机启动 U 盘制作完成！原 $QCOW2 未做任何修改。"
echo "     重启后在主板 Boot Menu 选择 UEFI: USB (S1) 即可启动 Syle + Windows 11。"
echo "     后续更新 Syle 内核只需运行: sudo $0 $DEV --esp-only"
