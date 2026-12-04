#!/usr/bin/env python3
"""串口登录 fnOS 并执行诊断命令。"""
import os
import re
import sys
import time

import serial

PORT = '/dev/ttyUSB0'
BAUD = 115200
USER = os.environ.get('FNOS_USER', 'root')
PWD = os.environ.get('FNOS_PWD', '')

ANSI_RE = re.compile(rb'\x1b\[[0-9;?]*[a-zA-Z]')
PROMPT_RE = re.compile(r'[#$]\s*$', re.M)


def clean(d: bytes) -> str:
    return ANSI_RE.sub(b'', d).decode('utf-8', 'replace')


def rd(ser, secs=2.0):
    out = b''
    end = time.time() + secs
    while time.time() < end:
        try:
            d = ser.read(4096)
        except serial.SerialException:
            break
        if d:
            out += d
    return clean(out)


def main():
    cmds = sys.argv[1:]
    if not PWD:
        print("请设置环境变量 FNOS_PWD")
        return
    ser = serial.Serial(PORT, BAUD, timeout=0.2)
    ser.write(b'\r')
    time.sleep(1.5)
    ser.read(16384)

    # 登录
    ser.write(USER.encode() + b'\r')
    time.sleep(1.5)
    rd(ser, 1)
    ser.write(PWD.encode() + b'\r')
    time.sleep(3)
    out = rd(ser, 3)
    print(out[-500:])

    if 'Password' in out and 'incorrect' not in out.lower():
        print("⚠️ 可能还在密码提示")

    for cmd in cmds:
        print(f"\n{'=' * 60}\n$ {cmd}\n{'=' * 60}")
        ser.write(cmd.encode() + b'\r')
        time.sleep(0.5)
        out = rd(ser, 5)
        print(out)

    ser.close()


if __name__ == '__main__':
    main()
