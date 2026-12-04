#!/bin/bash
# 把 p6 内核镜像写到 TF 卡 p1（FAT32），供 U-Boot fatload 读取
# 用法: sudo ./put_kernel_on_tf.sh
set -euo pipefail

KERNEL="/home/guigui/fnos-ec6109u/firmware/kernel_fnos_tf.bin"
TF_DEV="/dev/mmcblk0"
TF_P1="${TF_DEV}p1"

[ -f "$KERNEL" ] || { echo "❌ 内核镜像缺失: $KERNEL"; exit 1; }
[ -b "$TF_P1" ] || { echo "❌ TF 卡 p1 不存在: $TF_P1（卡插好了吗？）"; exit 1; }

echo "════════════════════════════════════════════════════"
echo " 写入内核到 TF 卡 p1"
echo "════════════════════════════════════════════════════"
echo "  内核: $KERNEL"
echo "  大小: $(stat -c %s "$KERNEL") 字节"
echo "  md5 : $(md5sum "$KERNEL" | cut -d' ' -f1)"
echo
lsblk -o NAME,SIZE,FSTYPE,LABEL "$TF_DEV" 2>/dev/null | sed 's/^/  /'
echo "════════════════════════════════════════════════════"
read -rp "确认写入 $TF_P1 吗？输入 YES: " ans
[ "$ans" = "YES" ] || { echo "已取消"; exit 1; }

# 卸载
umount "$TF_P1" 2>/dev/null || true

mkdir -p /mnt/tfboot
mount "$TF_P1" /mnt/tfboot

echo ">>> 拷贝内核"
cp -v "$KERNEL" /mnt/tfboot/kernel.bin
sync

echo ">>> 验证"
echo -n "  文件 md5: "
md5sum /mnt/tfboot/kernel.bin | cut -d' ' -f1
echo "  期望 md5: $(md5sum "$KERNEL" | cut -d' ' -f1)"

echo
echo ">>> TF p1 内容:"
ls -la /mnt/tfboot/ | sed 's/^/  /'

sync
umount /mnt/tfboot

echo
echo "════════════════════════════════════════════════════"
echo " ✅ 完成，可以拔 TF 卡插回盒子"
echo "════════════════════════════════════════════════════"
echo
echo " U-Boot 里执行（注意块数）:"
python3 -c "
import os
size=os.path.getsize('$KERNEL')
blocks=(size+511)//512
print(f'  mmc rescan 1')
print(f'  fatload mmc 1:1 0x2000000 kernel.bin')
print(f'  mmc write 0 0x2000000 28672 {blocks}')
print(f'  reset')
print()
print(f'  内核 {size:,} 字节 = {blocks:,} 块')
"
