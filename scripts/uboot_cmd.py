#!/usr/bin/env python3
"""U-Boot 命令行交互工具：抢占 autoboot 后执行指定命令。

用法: sudo python3 uboot_cmd.py "cmd1" "cmd2" ...
"""
import re
import sys
import time

import serial

PORT = '/dev/ttyUSB0'
BAUD = 115200

ANSI_RE = re.compile(rb'\x1b\[[0-9;?]*[a-zA-Z]')
BANNER_RE = re.compile(r'(Fastboot\s+\d|Hinas-u-boot)', re.I)
PROMPT_RE = re.compile(r'fastboot#\s*$', re.I | re.M)
KERNEL_RE = re.compile(r'Kernel command line|Booting Linux', re.I)


def clean(data: bytes) -> str:
    return ANSI_RE.sub(b'', data).decode('utf-8', 'replace')


def grab_prompt(ser: serial.Serial, timeout: float = 150.0) -> bool:
    """抢占 autoboot 进入命令行。"""
    buf = ""
    banner_seen = False
    blast_until = 0.0
    start = time.time()

    while time.time() - start < timeout:
        try:
            data = ser.read(512)
        except serial.SerialException as exc:
            print(f"\n串口错误: {exc}")
            return False
        if data:
            text = clean(data)
            sys.stdout.write(text)
            sys.stdout.flush()
            buf += text

            if not banner_seen and BANNER_RE.search(text):
                banner_seen = True
                blast_until = time.time() + 6.0
                print("\n[横幅出现，连发 Ctrl+C]")

            if KERNEL_RE.search(text):
                print("\n❌ 内核已启动")
                return False

        if banner_seen and time.time() < blast_until:
            ser.write(b'\x03')
            time.sleep(0.025)

        if banner_seen and PROMPT_RE.search(buf[-3000:]):
            print("\n✅ 已进入命令行")
            return True

    print("\n❌ 超时")
    return False


def run_cmd(ser: serial.Serial, cmd: str, wait: float = 2.5) -> str:
    """执行一条命令，返回输出。"""
    print(f"\n>>> {cmd}")
    ser.reset_input_buffer()
    ser.write(cmd.encode() + b'\r')
    out = ""
    start = time.time()
    while time.time() - start < wait:
        try:
            data = ser.read(1024)
        except serial.SerialException:
            break
        if data:
            text = clean(data)
            out += text
            sys.stdout.write(text)
            sys.stdout.flush()
            if PROMPT_RE.search(out):
                break
    return out


def main() -> int:
    cmds = sys.argv[1:]
    if not cmds:
        print("用法: sudo python3 uboot_cmd.py \"cmd1\" \"cmd2\" ...")
        return 1

    ser = serial.Serial(PORT, BAUD, timeout=0.05)
    ser.reset_input_buffer()
    print("=" * 60)
    print(" U-Boot 命令执行")
    print("=" * 60)
    print(">>> 请给盒子上电\n")

    if not grab_prompt(ser):
        ser.close()
        return 1

    time.sleep(0.5)
    ser.reset_input_buffer()

    for cmd in cmds:
        run_cmd(ser, cmd)

    ser.close()
    print("\n" + "=" * 60)
    print(" 完成")
    print("=" * 60)
    return 0


if __name__ == '__main__':
    sys.exit(main())
