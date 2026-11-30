#!/usr/bin/env bash
# Install persistent raw-device read/write access for javion's new USB disk.
set -euo pipefail
[[ $EUID == 0 ]] || { echo "请通过 sudo 运行此脚本" >&2; exit 1; }
id javion >/dev/null
command -v setfacl >/dev/null
rule=/etc/udev/rules.d/99-syle-new-usb-javion-rw.rules
expected='ACTION=="add|change", SUBSYSTEM=="block", ENV{DEVTYPE}=="disk|partition", ENV{ID_BUS}=="usb", ENV{ID_VENDOR_ID}=="152d", ENV{ID_MODEL_ID}=="0583", ENV{ID_SERIAL}=="NVME_USB_3.2_0123456789ABC-0:0", RUN+="/usr/bin/setfacl -m u:javion:rw- $devnode"'
if [[ -e $rule ]] && [[ $(cat "$rule") != "$expected" ]]; then
    echo "已有不同规则，请检查 $rule" >&2
    exit 1
fi
printf '%s\n' "$expected" > "$rule"
chmod 644 "$rule"
udevadm control --reload-rules
udevadm trigger --action=change --subsystem-match=block --property-match=ID_SERIAL=NVME_USB_3.2_0123456789ABC-0:0
udevadm settle
echo "规则已安装，当前设备 ACL 如下"
for device in /dev/disk/by-id/usb-NVME_USB_3.2_0123456789ABC-0:0*; do
    [[ -b $device ]] || continue
    getfacl -cp "$device"
done
