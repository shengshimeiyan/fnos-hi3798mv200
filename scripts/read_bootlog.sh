#!/usr/bin/env bash
# 从 p6 分区偏移 38MB 读回 initramfs 写入的启动日志。
# 用法: ./read_bootlog.sh [盒子IP]
set -u
BOX="${1:-192.168.1.6}"
KEY=/home/guigui/.ssh/id_ed25519_nas
OUT=/home/guigui/mainline-work/bootlog_from_p6.txt
OPT=(-i "$KEY" -o StrictHostKeyChecking=no -o UserKnownHostsFile=/dev/null -o ConnectTimeout=8)

ping -c1 -W2 "$BOX" >/dev/null 2>&1 || { echo "盒子 $BOX 不可达"; exit 1; }

echo "=== 读取 p6 偏移 38MB 起的 4MB ==="
ssh "${OPT[@]}" "root@$BOX" "
dd if=/dev/mmcblk0p6 bs=1M skip=38 count=4 2>/dev/null | md5sum | cut -d' ' -f1
" 2>/dev/null | tail -1

ssh "${OPT[@]}" "root@$BOX" \
  "dd if=/dev/mmcblk0p6 bs=1M skip=38 count=4 2>/dev/null | base64" 2>/dev/null \
  | base64 -d > "$OUT.raw" 2>/dev/null

if [ ! -s "$OUT.raw" ]; then
  echo "❌ 读取失败或为空"
  exit 1
fi

# 全零说明日志区被恢复流程抹掉了
if [ "$(tr -d '\0' < "$OUT.raw" | wc -c)" -eq 0 ]; then
  echo "❌ 该区域全为零 —— 说明恢复 v8 时 p6 尾部被清零，此方案不可行"
  exact=0
else
  # 去掉尾部零填充
  tr -d '\0' < "$OUT.raw" > "$OUT"
  exact=1
  echo "✅ 取到 $(wc -c < "$OUT") 字节日志 → $OUT"
fi

rm -f "$OUT.raw"
[ "$exact" = 1 ] && { echo "=== 前 80 行 ==="; head -80 "$OUT"; }
exit 0
