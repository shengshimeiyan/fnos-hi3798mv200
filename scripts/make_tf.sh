#!/bin/bash
# 制作 fnOS TF 卡（在本机运行，TF 卡插读卡器）
#
# 布局（28.97 GiB TF 卡）：
#   p1  BOOT   fat32   512 MiB   (UUID 1B80-2EBF)
#   p2  rootfs btrfs   6 GiB     (UUID 3cef772f-2378-488d-b648-afe895b114af)
#   p3  swap   linux   4 GiB
#   p4  data   btrfs   剩余 ~18.5 GiB
#
# 用法: sudo ./make_tf.sh /dev/sdX

set -euo pipefail

DEV="${1:-}"
BASE_IMG="/home/guigui/ec6109u-repo/fnnas-official-arm64-image_amlogic_1252.img"

# 基础镜像 p2 偏移（扇区）
P2_OFFSET=1173504
P2_SECTORS=6875136

ROOTFS_UUID="3cef772f-2378-488d-b648-afe895b114af"
BOOT_UUID="1B80-2EBF"

[ -n "$DEV" ] || { echo "用法: sudo $0 /dev/sdX"; exit 1; }
[ -b "$DEV" ] || { echo "❌ $DEV 不是块设备"; exit 1; }
[ -f "$BASE_IMG" ] || { echo "❌ 基础镜像缺失: $BASE_IMG"; exit 1; }

echo "════════════════════════════════════════════════════"
echo " 目标设备: $DEV"
lsblk -o NAME,SIZE,MODEL,FSTYPE "$DEV" 2>/dev/null || true
echo "════════════════════════════════════════════════════"
read -rp "确认要格式化 $DEV 吗？输入 YES 继续: " ans
[ "$ans" = "YES" ] || { echo "已取消"; exit 1; }

# ---- 卸载所有分区 ----
for p in "${DEV}"?*; do
    [ -b "$p" ] && umount "$p" 2>/dev/null || true
done

# ---- 分区 ----
echo ">>> 分区中..."
wipefs -a "$DEV" >/dev/null 2>&1 || true
parted -s "$DEV" mklabel msdos
parted -s "$DEV" unit MiB \
    mkpart primary fat32 1 513 \
    mkpart primary btrfs 513 6657 \
    mkpart primary linux-swap 6657 10753 \
    mkpart primary btrfs 10753 100%
parted -s "$DEV" set 1 lba on
parted -s "$DEV" set 2 boot off
partprobe "$DEV" 2>/dev/null || true
sleep 2

# 分区号可能不是 p1/p2（如 mmcblk0 用 pN，sdX 用 N）
case "$DEV" in
    *mmcblk*|*nvme*) SUF="p" ;;
    *)               SUF=""  ;;
esac
P1="${DEV}${SUF}1"; P2="${DEV}${SUF}2"; P3="${DEV}${SUF}3"; P4="${DEV}${SUF}4"

# ---- 格式化 ----
echo ">>> 格式化 p1 (BOOT fat32)..."
mkfs.vfat -F 32 -n BOOT -i "${BOOT_UUID//-/}" "$P1" >/dev/null

echo ">>> 格式化 p2 (rootfs btrfs)..."
mkfs.btrfs -f -L rootfs -U "$ROOTFS_UUID" "$P2" >/dev/null

echo ">>> 格式化 p3 (swap)..."
mkswap -L swap "$P3" >/dev/null

echo ">>> 格式化 p4 (data btrfs)..."
mkfs.btrfs -f -L fnos-data "$P4" >/dev/null

# ---- 写入 rootfs ----
echo ">>> 挂载基础镜像 p2..."
mkdir -p /mnt/baseimg /mnt/tfroot
mount -o "loop,ro,offset=$((P2_OFFSET*512)),sizelimit=$((P2_SECTORS*512))" \
      "$BASE_IMG" /mnt/baseimg

echo ">>> 挂载 TF p2..."
mount "$P2" /mnt/tfroot

echo ">>> rsync rootfs（约 2.2GB，10-20 分钟）..."
rsync -aHAX --numeric-ids --info=progress2 \
      /mnt/baseimg/ /mnt/tfroot/

# ---- rootfs 调整 ----
echo ">>> 调整 fstab..."
cat > /mnt/tfroot/etc/fstab <<EOF
# <file system> <mount point>   <type>  <options>                       <dump> <pass>
UUID=${ROOTFS_UUID}	/	btrfs	defaults,noatime,compress=zstd:1	0	1
UUID=${BOOT_UUID}	/boot	vfat	defaults,noatime			0	2
UUID=$(blkid -o value -s UUID "$P3")	none	swap	sw				0	0
UUID=$(blkid -o value -s UUID "$P4")	/vol1	btrfs	defaults,noatime,compress=zstd:1	0	2
tmpfs			/tmp	tmpfs	defaults,nosuid				0	0
EOF

echo ">>> 禁用占资源的服务（1GB 内存）..."
for s in trim_app_center trim_sac trim_sharelink mediasrv imagesrv \
         ai_manager face_det img2vec auto_thumbnailer dockermgr \
         libvirtd ovs-vswitchd nut-server nfs-server samba-ad-dc \
         trim_downloader trim_photos; do
    ln -sf /dev/null "/mnt/tfroot/etc/systemd/system/${s}.service" 2>/dev/null || true
done

echo ">>> 创建 zram swap 配置（替代 4G swapfile）..."
mkdir -p /mnt/tfroot/etc/systemd/zram-generator.conf.d
cat > /mnt/tfroot/etc/systemd/zram-generator.conf.d/trim.conf <<'EOF'
[zram0]
zram-size = min(ram / 2, 1024)
compression-algorithm = zstd
EOF

echo ">>> 同步..."
sync
umount /mnt/tfroot
umount /mnt/baseimg

echo
echo "════════════════════════════════════════════════════"
echo " ✅ TF 卡制作完成"
echo "════════════════════════════════════════════════════"
blkid "$P1" "$P2" "$P3" "$P4" 2>/dev/null
echo
echo " 记住 p2 的 PARTUUID（要写进 DTS bootargs）:"
blkid -o value -s PARTUUID "$P2" 2>/dev/null | sed 's/^/   /'
