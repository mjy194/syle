#!/usr/bin/env bash
# Install the local Syle boot files on the approved USB ESP.
set -euo pipefail
die() { echo "$*" >&2; exit 1; }
mode=${1:---esp-only}
[[ $# -le 1 && ( $mode == --esp-only || $mode == --efi-only ) ]] || die "用法: $0 [--esp-only|--efi-only]"
[[ $EUID == 0 ]] || die "请用 sudo 运行"
for tool in lsblk mount umount dd cmp sync df; do
    command -v "$tool" >/dev/null || die "缺少 $tool"
done
part() {
    local path="/dev/disk/by-partuuid/$1"
    [[ -b $path ]] || die "找不到分区 $1"
    readlink -f "$path"
}
repo=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)
[[ -n ${SYLE_BUILD_DIR:-} ]] || die "请通过 SYLE_BUILD_DIR 指定本次要部署的 Windows 裸机构建目录"
built="$SYLE_BUILD_DIR/source/efi/build"
seed="$repo/efi/build/m2-run-v1/esp/syle/disk.img"
newesp=$(part 11c4e711-76bb-49b5-aade-45bab3e5b363)
disk=$(lsblk -dnpo PKNAME "$newesp")
[[ $(lsblk -dno TRAN "$disk") == usb ]] || die "目标不是 USB 磁盘"
[[ -z $(lsblk -nro MOUNTPOINTS "$newesp" | tr -d '[:space:]') ]] || die "$newesp 已挂载，请先卸载"
loader="$built/firmware-disk-BOOTX64.EFI"
kernel="$built/krnl-firmware-disk.elf"
mgmt="$built/firmware-mgmt.elf"
[[ -s $loader ]] || die "缺少 $loader"
tmp=$(mktemp -d)
cleanup() {
    if mountpoint -q "$tmp"; then umount "$tmp" || return; fi
    rmdir "$tmp"
}
trap cleanup EXIT
mount -t vfat -o ro "$newesp" "$tmp"
boot="$tmp/EFI/BOOT/BOOTx64.EFI"
[[ ! -e "$boot" || -f "$boot" ]] || die "默认启动路径不是文件"
need=$(stat -c %s "$loader")
sources=("$kernel" "$mgmt" "$seed")
names=(krnl.elf mgmt.elf disk.img)
if [[ $mode == --esp-only ]]; then
    [[ ! -e "$tmp/syle" || -d "$tmp/syle" ]] || die "/syle 不是目录"
    for i in "${!sources[@]}"; do
        source_file=${sources[i]}
        dest="$tmp/syle/${names[i]}"
        [[ -s $source_file ]] || die "缺少 $source_file"
        if [[ -e $dest ]]; then
            cmp -s "$source_file" "$dest" || die "$dest 与本地版本不同，已保留原文件"
        else
            need=$((need + $(stat -c %s "$source_file")))
        fi
    done
fi
if [[ -f "$boot" ]]; then
    need=$((need + $(stat -c %s "$boot")))
fi
free=$(df -B1 --output=avail "$tmp" | tail -1)
(( free >= need + 2097152 )) || die "新 ESP 空间不足"
mount -o remount,rw "$tmp"
mkdir -p "$tmp/EFI/BOOT"
copy_verified() {
    cp --sparse=never "$1" "$2"
    cmp "$1" "$2"
}
if [[ $mode == --esp-only ]]; then
    mkdir -p "$tmp/syle"
    for i in "${!sources[@]}"; do
        dest="$tmp/syle/${names[i]}"
        if [[ ! -e $dest ]]; then copy_verified "${sources[i]}" "$dest"; fi
    done
    if [[ ! -e "$tmp/syle/boot.cfg" ]]; then
        printf '%s\n' default=normal timeout=3 title=Syle > "$tmp/syle/boot.cfg"
    fi
    if [[ ! -e "$tmp/syle/boot.log" ]]; then
        dd if=/dev/zero of="$tmp/syle/boot.log" bs=256K count=1 status=none
    fi
fi
if [[ -f "$boot" ]] && ! cmp -s "$boot" "$loader"; then
    backup=$(mktemp "$tmp/EFI/BOOT/BOOTx64.EFI.bak.XXXXXXXX")
    copy_verified "$boot" "$backup"
    sync -f "$tmp"
    echo "原启动器已备份到 ${backup#"$tmp"}"
fi
staged=$(mktemp "$tmp/EFI/BOOT/Syle.XXXXXXXX")
copy_verified "$loader" "$staged"
mv -fT "$staged" "$boot"
cmp "$loader" "$boot"
sync -f "$tmp"
umount "$tmp"
echo '部署和校验完成。请仅连接新盘，在主板启动菜单选择该 U 盘的 UEFI 启动项。'
