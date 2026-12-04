#!/usr/bin/env python3
"""抢占 U-Boot autoboot 窗口。

关键：不要在上电前就狂发 Ctrl+C（bootrom 阶段会把输入冲掉）。
必须等到 Fastboot / Hinas 横幅出现后再连续发送 0x03。
"""
import re
import sys
import time

import serial

PORT = '/dev/ttyUSB0'
BAUD = 115200

ANSI_RE = re.compile(rb'\x1b\[[0-9;?]*[a-zA-Z]')
# U-Boot 横幅标志（出现后才是 autoboot 窗口）
BANNER_RE = re.compile(r'(Fastboot\s+\d|Hinas-u-boot|U-Boot\s+\d)', re.I)
# 真正的命令行提示符（行尾 > 或 #）
PROMPT_RE = re.compile(r'(?:^|\n)[^\n]{0,30}[>#]\s*$')
# 内核已启动的标志
KERNEL_RE = re.compile(r'Kernel command line|Booting Linux|Uncompressing', re.I)


def clean(data: bytes) -> str:
    return ANSI_RE.sub(b'', data).decode('utf-8', 'replace')


def main() -> int:
    ser = serial.Serial(PORT, BAUD, timeout=0.05)
    ser.reset_input_buffer()
    print("=" * 60)
    print(" U-Boot autoboot 抢占")
    print("=" * 60)
    print(">>> 请给盒子上电（脚本会等 150 秒）")
    print(">>> 看到 Fastboot 横幅后会自动连发 Ctrl+C\n")

    buf = ""
    banner_seen = False
    blast_until = 0.0
    start = time.time()

    while time.time() - start < 150:
        try:
            data = ser.read(512)
        except serial.SerialException as exc:
            print(f"\n串口错误: {exc}")
            break

        if data:
            text = clean(data)
            sys.stdout.write(text)
            sys.stdout.flush()
            buf += text

            # 看到横幅 → 开始爆破窗口
            if not banner_seen and BANNER_RE.search(text):
                banner_seen = True
                blast_until = time.time() + 6.0
                print("\n[检测到 U-Boot 横幅，开始连发 Ctrl+C]")

            # 内核已经起来了 → 失败
            if KERNEL_RE.search(text):
                print("\n\n❌ 内核已启动，没抢到窗口")
                ser.close()
                return 2

        # 爆破阶段：每 25ms 发一个 Ctrl+C
        if banner_seen and time.time() < blast_until:
            ser.write(b'\x03')
            time.sleep(0.025)

        # 检测真正的提示符
        if banner_seen and PROMPT_RE.search(buf[-2000:]):
            print("\n\n✅ 抢到 U-Boot 命令行！")
            break

    if not banner_seen:
        print("\n\n❌ 未检测到 U-Boot 横幅（盒子没上电？）")
        ser.close()
        return 1

    # 二次确认：发回车看有没有提示符
    print("\n>>> 发回车确认提示符...")
    ser.reset_input_buffer()
    for _ in range(3):
        ser.write(b'\r')
        time.sleep(0.6)
        try:
            data = ser.read(2048)
        except serial.SerialException:
            break
        if data:
            text = clean(data)
            sys.stdout.write(text)
            sys.stdout.flush()

    # 探测命令
    print("\n" + "=" * 60)
    print(" 探测 U-Boot 命令")
    print("=" * 60)
    for cmd in ('help', 'mmc list'):
        print(f"\n--- {cmd} ---")
        ser.write(cmd.encode() + b'\r')
        time.sleep(2.0)
        try:
            data = ser.read(8192)
        except serial.SerialException:
            break
        print(clean(data)[:1500])

    ser.close()
    return 0


if __name__ == '__main__':
    sys.exit(main())
