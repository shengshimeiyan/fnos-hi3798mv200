#!/usr/bin/env python3
"""通过串口尝试登录 fnOS 控制台，成功后执行诊断命令。"""
import re
import sys
import time

import serial

PORT = '/dev/ttyUSB0'
BAUD = 115200

ANSI_RE = re.compile(rb'\x1b\[[0-9;?]*[a-zA-Z]')

CANDIDATES = [
    ('root', 'fnos'),
    ('root', 'root'),
    ('root', 'password'),
    ('root', 'toor'),
    ('root', '123456'),
    ('root', 'admin'),
    ('root', 'fnOS'),
    ('root', 'Fnos123456'),
]


def clean(data: bytes) -> str:
    return ANSI_RE.sub(b'', data).decode('utf-8', 'replace')


def read_for(ser, secs=1.5):
    out = b''
    end = time.time() + secs
    while time.time() < end:
        try:
            d = ser.read(1024)
        except serial.SerialException:
            break
        if d:
            out += d
    return clean(out)


def main() -> int:
    ser = serial.Serial(PORT, BAUD, timeout=0.2)
    print("=" * 60)
    print(" fnOS 串口登录尝试")
    print("=" * 60)

    # 唤醒登录提示
    ser.write(b'\r')
    time.sleep(1)
    print(read_for(ser, 2))

    for user, pwd in CANDIDATES:
        print(f"\n>>> 尝试 {user} / {pwd}")
        ser.write(b'\r')
        time.sleep(0.5)
        ser.read(4096)

        ser.write(user.encode() + b'\r')
        time.sleep(1.2)
        out = read_for(ser, 1.5)
        print(out.strip()[:200])

        if 'assword' not in out and 'login' not in out.lower():
            print("   ⚠️  未出现密码提示")

        ser.write(pwd.encode() + b'\r')
        time.sleep(2.0)
        out = read_for(ser, 2.5)
        print(out.strip()[:400])

        if re.search(r'[#$]\s*$', out, re.M) and 'incorrect' not in out.lower() \
                and 'Login incorrect' not in out:
            print(f"\n✅ 登录成功: {user} / {pwd}")
            # 执行诊断
            for cmd in ('uname -a', 'findmnt -n -o SOURCE,FSTYPE /',
                        'systemctl is-system-running'):
                ser.write(cmd.encode() + b'\r')
                time.sleep(1.5)
                print(read_for(ser, 2))
            ser.close()
            return 0

        if 'incorrect' in out.lower():
            print("   ❌ 密码错误")
            continue

    ser.close()
    print("\n" + "=" * 60)
    print(" ❌ 所有候选密码都失败")
    print("=" * 60)
    print("\n需要拔 TF 卡到本机，直接改 /etc/shadow 或数据库")
    return 1


if __name__ == '__main__':
    sys.exit(main())
