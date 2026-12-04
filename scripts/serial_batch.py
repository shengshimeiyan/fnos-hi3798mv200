#!/usr/bin/env python3
"""串口登录并批量执行命令，输出到文件避免截断。"""
import os
import re
import sys
import time

import serial

PORT = '/dev/ttyUSB0'
BAUD = 115200
USER = os.environ.get('FNOS_USER', 'root')
PWD = os.environ.get('FNOS_PWD', '')
MARK = '___CMD_DONE___'

ANSI_RE = re.compile(rb'\x1b\[[0-9;?]*[a-zA-Z]')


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
    script = sys.argv[1]
    with open(script) as fh:
        cmds = [ln.strip() for ln in fh
                if ln.strip() and not ln.startswith('#')]

    ser = serial.Serial(PORT, BAUD, timeout=0.2)
    ser.write(b'\r')
    time.sleep(1.5)
    ser.read(16384)

    ser.write(USER.encode() + b'\r')
    time.sleep(1.2)
    rd(ser, 0.8)
    ser.write(PWD.encode() + b'\r')
    time.sleep(3)
    rd(ser, 2)

    for cmd in cmds:
        # 用 mark 界定输出结束
        wrapped = f'{cmd}; echo {MARK}'
        ser.write(wrapped.encode() + b'\r')
        buf = ''
        start = time.time()
        while time.time() - start < 30:
            chunk = rd(ser, 1.0)
            buf += chunk
            if MARK in buf:
                break
        body = buf.split(cmd, 1)[-1] if cmd in buf else buf
        body = body.split(MARK)[0]
        print(f'\n### {cmd}\n{body.strip()}\n')

    ser.close()


if __name__ == '__main__':
    main()
