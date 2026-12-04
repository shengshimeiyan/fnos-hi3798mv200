#!/bin/bash
# 制作 U 盘强刷盘（EC6109U / Hi3798MV200）
# 用法: sudo ./make_usb_flash.sh /dev/sdX
set -euo pipefail

SRC="/home/guigui/usbflash-7.4"
DEV="${1:-}"

[ -n "$DEV" ] || { echo "用法: sudo $0 /dev/sdX"; exit 1; }
[ -b "$DEV" ] || { echo "❌ $DEV 不是块设备"; exit 1; }
[ -d "$SRC" ] || { echo "❌ 源目录缺失: $SRC"; exit 1; }

echo "════════════════════════════════════════════════════"
echo " 目标 U 盘: $DEV"
lsblk -o NAME,SIZE,MODEL,FSTYPE,LABEL "$DEV" 2>/dev/null || true
echo "════════════════════════════════════════════════════"
read -rp "确认格式化 $DEV 吗？输入 YES: " ans
[ "$ans" = "YES" ] || { echo "已取消"; exit 1; }

# 卸载
for p in "${DEV}"?*; do
    [ -b "$p" ] && umount "$p" 2>/dev/null || true
done

echo ">>> 写入 MBR + FAT32 分区"
wipefs -a "$DEV" >/dev/null 2>&1 || true
parted -s "$DEV" mklabel msdos
parted -s "$DEV" unit MiB mkpart primary fat32 1 100%
parted -s "$DEV" set 1 lba on
partprobe "$DEV" 2>/dev/null || true
sleep 2

case "$DEV" in
    *mmcblk*|*nvme*) P1="${DEV}p1" ;;
    *)               P1="${DEV}1"  ;;
esac

echo ">>> 格式化 FAT32"
mkfs.vfat -F 32 -n USBBOOT "$P1" >/dev/null

echo ">>> 挂载并拷贝"
mkdir -p /mnt/usbflash
mount "$P1" /mnt/usbflash

cp -rv "$SRC"/. /mnt/usbflash/ 2>&1 | tail -20

echo ">>> 同步"
sync
umount /mnt/usbflash

echo
echo "════════════════════════════════════════════════════"
echo " ✅ U 盘制作完成"
echo "════════════════════════════════════════════════════"
mount "$P1" /mnt/usbflash
echo "根目录:"
ls -la /mnt/usbflash/ | sed 's/^/  /'
echo
echo "mv200/:"
ls -la /mnt/usbflash/mv200/ | sed 's/^/  /'
umount /mnt/usbflash
