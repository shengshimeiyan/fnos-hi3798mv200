#!/bin/bash
# fnOS 启动验证：串口日志 + SSH 探测
# 用法: ./verify_boot.sh [等待秒数=180]

SECS="${1:-180}"
LOG="/home/guigui/fnos-boot.log"
PORT=/dev/ttyUSB0

echo "════════════════════════════════════════════════════"
echo " fnOS 启动验证"
echo "════════════════════════════════════════════════════"

# ---- 1. 串口监听 ----
echo ">>> 打开串口 $PORT @ 115200（${SECS}s）"
echo ">>> 现在请给盒子断电重启"
echo

sudo -n python3 - "$LOG" "$SECS" "$PORT" <<'PY' &
import serial, time, sys, re
out, secs, port = sys.argv[1], int(sys.argv[2]), sys.argv[3]
s = serial.Serial(port, 115200, timeout=0.5)
start = time.time()
with open(out, 'wb') as f:
    while time.time() - start < secs:
        try:
            d = s.read(4096)
        except Exception:
            break
        if d:
            f.write(d); f.flush()
            t = re.sub(rb'\x1b\[[0-9;?]*[a-zA-Z]', b'', d).decode('utf-8','replace')
            sys.stdout.write(t); sys.stdout.flush()
s.close()
PY
SERIAL_PID=$!

# ---- 2. 同时轮询网络 ----
echo ">>> 同时轮询 192.168.1.6 ..."
for i in $(seq 1 $((SECS/3))); do
    if timeout 2 ping -c1 -W1 192.168.1.6 >/dev/null 2>&1; then
        echo
        echo "════════════════════════════════════════════════════"
        echo " ✅ 网络已通！192.168.1.6 响应 ping（${i}0 秒后）"
        echo "════════════════════════════════════════════════════"
        break
    fi
    sleep 3
done

wait $SERIAL_PID 2>/dev/null

# ---- 3. 结果分析 ----
echo
echo "════════════════════════════════════════════════════"
echo " 日志分析"
echo "════════════════════════════════════════════════════"

if [ ! -s "$LOG" ]; then
    echo " ❌ 无串口输出（盒子未启动 / 串口未接 / 波特率不对）"
    exit 1
fi

echo " 日志大小: $(stat -c %s "$LOG") 字节"
echo

echo "--- U-Boot 阶段 ---"
grep -aiE "U-Boot|fastboot|Hit any key" "$LOG" | head -3 || echo "  (无)"

echo "--- 内核启动 ---"
grep -aiE "Booting Linux|Linux version|Kernel command line" "$LOG" | head -3 || echo "  (无)"

echo "--- rootfs 挂载 ---"
grep -aiE "btrfs|VFS: Mounted root|UUID=3cef772f|mmcblk1" "$LOG" | head -5 || echo "  (无)"

echo "--- systemd ---"
grep -aiE "systemd\[1\]|Reached target|Started " "$LOG" | tail -5 || echo "  (无)"

echo "--- 错误 ---"
grep -aiE "Kernel panic|Unable to mount|not syncing|Failed to|error" "$LOG" | head -8 || echo "  ✅ 无错误"

echo
echo "--- 最后 15 行 ---"
tail -15 "$LOG" | sed 's/^/  /'
