#!/usr/bin/env bash
# 一次性写入 p2(bootargs, 带 netconsole) + p6(主线内核)，并回读校验。
set -u
BOX="${1:-192.168.1.6}"
KEY=/home/guigui/.ssh/id_ed25519_nas
WORK=/home/guigui/mainline-work
OPT=(-i "$KEY" -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o ConnectTimeout=8)

KIMG=$WORK/mainline_netcon.bin
BARGS=$WORK/bootargs_netcon.bin
for f in "$KIMG" "$BARGS"; do
  [ -f "$f" ] || { echo "缺少 $f"; exit 1; }
done

KMD5=$(md5sum "$KIMG" | cut -d' ' -f1)
BMD5=$(md5sum "$BARGS" | cut -d' ' -f1)
KSZ=$(stat -c%s "$KIMG")
BSZ=$(stat -c%s "$BARGS")
echo "内核   $KSZ 字节  md5=$KMD5"
echo "bootargs $BSZ 字节  md5=$BMD5"

ping -c1 -W2 "$BOX" >/dev/null 2>&1 || { echo "盒子 $BOX 不可达"; exit 1; }

echo "=== 上传 ==="
scp "${OPT[@]}" "$KIMG"  "root@$BOX:/root/mk.bin"  || exit 1
scp "${OPT[@]}" "$BARGS" "root@$BOX:/root/ba.bin"  || exit 1

echo "=== 备份 + 写入 ==="
ssh "${OPT[@]}" "root@$BOX" "
set -e
KSZ=$KSZ; BSZ=$BSZ
dd if=/dev/mmcblk0p2 of=/root/p2_ORIG.bin bs=1M count=4 2>/dev/null
dd if=/dev/mmcblk0p6 of=/root/p6_ORIG.bin bs=1M count=40 2>/dev/null
echo \"p2 备份 md5: \$(md5sum /root/p2_ORIG.bin | cut -d' ' -f1)\"
echo \"p6 备份 md5: \$(md5sum /root/p6_ORIG.bin | cut -d' ' -f1)\"

dd if=/root/ba.bin of=/dev/mmcblk0p2 bs=1M conv=fsync 2>&1 | tail -1
dd if=/root/mk.bin of=/dev/mmcblk0p6 bs=1M conv=fsync 2>&1 | tail -1
sync

dd if=/dev/mmcblk0p2 of=/tmp/v2.bin bs=1M count=1 2>/dev/null
dd if=/dev/mmcblk0p6 of=/tmp/v6.bin bs=1M count=31 2>/dev/null
echo \"p2 回读: \$(head -c \$BSZ /tmp/v2.bin | md5sum | cut -d' ' -f1)\"
echo \"p6 回读: \$(head -c \$KSZ /tmp/v6.bin | md5sum | cut -d' ' -f1)\"
rm -f /tmp/v2.bin /tmp/v6.bin
" 2>&1 | grep -vE 'post-quantum|store now|upgraded|openssh.com|Permanently'

echo "期望 p2=$BMD5"
echo "期望 p6=$KMD5"
echo "=== 完成，可以重启 ==="
