#!/usr/bin/env python3
"""通过串口进 U-Boot 命令行，探测可用的刷机命令。

流程：
1. 打开串口，循环发送 Ctrl+C 打断 autoboot
2. 进入 U-Boot 命令行后探测 mmc / fatload / mmc write 支持
"""
import re
import sys
import time

import serial

PORT = '/dev/ttyUSB0'
BAUD = 115200

ANSI_RE = re.compile(rb'\x1b\[[0-9;?]*[a-zA-Z]')
PROMPT_RE = re.compile(r'(U-Boot>|hisilicon#|Fastboot#|Hinas)', re.I | re.M)


def clean(data: bytes) -> str:
    return ANSI_RE.sub(b'', data).decode('utf-8', 'replace')


def main() -> int:
    print("=" * 60)
    print(" U-Boot 串口恢复工具")
    print("=" * 60)

    ser = serial.Serial(PORT, BAUD, timeout=0.3)
    print(f"串口已打开 {PORT} @ {BAUD}")
    ser.reset_input_buffer()

    print("\n>>> 等待 U-Boot 提示符（请给盒子上电）...")
    print(">>> 看到 'Press Ctrl+C to stop autoboot' 时自动打断\n")

    got_prompt = False
    for attempt in range(120):  # 最多约 60 秒
        ser.write(b'\x03')
        time.sleep(0.5)
        try:
            data = ser.read(4096)
        except serial.SerialException as exc:
            print(f"\n串口读取失败: {exc}")
            break
        if not data:
            continue
        text = clean(data)
        sys.stdout.write(text)
        sys.stdout.flush()
        if PROMPT_RE.search(text):
            got_prompt = True
            print(f"\n✅ 进入 U-Boot 命令行（第 {attempt + 1} 次尝试）")
            break

    if not got_prompt:
        print("\n❌ 未能进入 U-Boot 命令行（可能已过 autoboot 窗口）")
        print("   请断电重启后再试")
        ser.close()
        return 1

    time.sleep(1)
    ser.reset_input_buffer()

    print("\n" + "=" * 60)
    print(" 探测 U-Boot 能力")
    print("=" * 60)

    for cmd in ('help', 'mmc list', 'version'):
        print(f"\n--- {cmd} ---")
        ser.write(cmd.encode() + b'\r')
        time.sleep(1.5)
        try:
            data = ser.read(8192)
        except serial.SerialException as exc:
            print(f"读取失败: {exc}")
            continue
        print(clean(data)[:2000])

    ser.close()
    return 0


if __name__ == '__main__':
    sys.exit(main())
