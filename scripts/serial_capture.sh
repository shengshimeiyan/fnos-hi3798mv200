#!/usr/bin/env bash
# 串口抓取封装。用法: ./serial_capture.sh <输出文件> [秒数=60]
# 盒子需要断电重启才能产生日志，脚本会在指定时长内持续记录。
set -u
OUT="${1:-serial.log}"
SECS="${2:-60}"
PORT=/dev/ttyUSB0
BAUD=115200

[ -c "$PORT" ] || { echo "串口 $PORT 不存在（CH340 插好了吗？）"; exit 1; }

echo "抓取 $PORT @ $BAUD → $OUT  (${SECS}s)"
echo "现在请给盒子断电重启。"

sudo -n python3 - "$OUT" "$SECS" "$PORT" "$BAUD" <<'PY'
import sys
import time

import serial

out, secs, port, baud = sys.argv[1], float(sys.argv[2]), sys.argv[3], int(sys.argv[4])
try:
    ser = serial.Serial(port, baud, timeout=0.3)
except PermissionError:
    sys.exit(f'无权访问 {port}，请用 sudo 运行')
except serial.SerialException as exc:
    sys.exit(f'打不开串口 {port}: {exc}')

start = time.time()
try:
    with open(out, 'wb') as fh:
        while time.time() - start < secs:
            chunk = ser.read(4096)
            if chunk:
                fh.write(chunk)
                fh.flush()
finally:
    ser.close()
print(f'[抓取结束 {secs:.0f}s]')
PY

# 摘要
if [ -s "$OUT" ]; then
  echo "=== 摘要 ==="
  tr -d '\000' < "$OUT" | grep -aE "Kernel command line|arch_timer|Machine model|Total of 4|EXT4-fs|mmcblk0p9|systemd|Run /|Freeing unused|Kernel panic|VFS:" | head -12
  echo "--- 锁死次数: $(tr -d '\000' < "$OUT" | grep -acE 'hard LOCKUP') ---"
fi
