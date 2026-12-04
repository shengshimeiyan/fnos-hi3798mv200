#!/usr/bin/env python3
"""通过串口 ymodem 把内核传进 U-Boot 内存，然后写入 eMMC p6。

流程：
1. 抢占 U-Boot autoboot
2. loady 0x2000000 <baud>   → U-Boot 进入 ymodem 接收
3. 用 ymodem 协议发送内核
4. 校验内存（可选）
5. mmc write 0 0x2000000 28672 <blocks>
6. reset
"""
import os
import re
import subprocess
import sys
import time

import serial

PORT = '/dev/ttyUSB0'
BASE_BAUD = 115200
KERNEL = '/home/guigui/fnos-ec6109u/firmware/kernel_fnos_tf.bin'
LOAD_ADDR = 0x2000000
P6_START_BLK = 28672

ANSI_RE = re.compile(rb'\x1b\[[0-9;?]*[a-zA-Z]')
BANNER_RE = re.compile(r'(Fastboot\s+\d|Hinas-u-boot)', re.I)
PROMPT_RE = re.compile(r'fastboot#\s*$', re.I | re.M)
KERNEL_RE = re.compile(r'Kernel command line|Booting Linux', re.I)


def clean(data: bytes) -> str:
    return ANSI_RE.sub(b'', data).decode('utf-8', 'replace')


def grab_prompt(ser: serial.Serial, timeout: float = 150.0) -> bool:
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


def run_cmd(ser: serial.Serial, cmd: str, wait: float = 3.0) -> str:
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


def ymodem_send(port: str, baud: int, filepath: str) -> bool:
    """用 lsz/sz 发 ymodem，或 python xmodem。"""
    size = os.path.getsize(filepath)
    print(f"\n>>> ymodem 传输 {filepath} ({size:,} 字节) @ {baud}")

    # 优先用 sz (lrzsz)
    if subprocess.run(['which', 'sz'], capture_output=True).returncode == 0:
        print(">>> 使用 sz (lrzsz)")
        cmd = ['sz', '--ymodem', '--binary', filepath]
    else:
        print("❌ 缺少 sz (lrzsz)，请安装: sudo apt install lrzsz")
        return False

    start = time.time()
    proc = subprocess.Popen(
        cmd,
        stdin=subprocess.DEVNULL,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
    )
    try:
        out, _ = proc.communicate(timeout=3600)
        elapsed = time.time() - start
        print(f">>> sz 输出: {out.decode('utf-8', 'replace')[:500]}")
        print(f">>> 耗时 {elapsed:.1f}s，速度 {size/elapsed/1024:.1f} KB/s")
        return proc.returncode == 0
    except subprocess.TimeoutExpired:
        proc.kill()
        print("❌ 传输超时")
        return False


def main() -> int:
    if not os.path.exists(KERNEL):
        print(f"❌ 内核不存在: {KERNEL}")
        return 1

    size = os.path.getsize(KERNEL)
    blocks = (size + 511) // 512
    print("=" * 60)
    print(" U-Boot 串口刷 p6")
    print("=" * 60)
    print(f"  内核: {KERNEL}")
    print(f"  大小: {size:,} 字节 ({blocks:,} 块)")
    print(f"  加载地址: 0x{LOAD_ADDR:x}")
    print(f"  p6 起始块: {P6_START_BLK}")
    print("=" * 60)

    ser = serial.Serial(PORT, BASE_BAUD, timeout=0.05)
    ser.reset_input_buffer()
    print(">>> 请给盒子上电\n")

    if not grab_prompt(ser):
        ser.close()
        return 1

    time.sleep(0.5)
    ser.reset_input_buffer()

    # 先确认 p6 内容（写前 md5 校验用不了，只能靠事后验证）
    run_cmd(ser, 'mmc dev 0')
    run_cmd(ser, f'mmc read 0 0x1000000 {P6_START_BLK} 4', wait=3)

    print("\n" + "=" * 60)
    print(" 准备 ymodem 传输")
    print("=" * 60)
    print(">>> 发送 loady 命令，U-Boot 会进入接收模式")
    print(">>> 然后需要另开终端用 sz 发送（或本脚本自动）")

    # 发送 loady
    ser.write(f'loady 0x{LOAD_ADDR:x} 115200\r'.encode())
    time.sleep(2)
    data = ser.read(4096)
    print(clean(data))

    ser.close()
    print("\n⚠️  loady 已就绪，但自动 ymodem 传输需要 lrzsz + 串口独占")
    print("   建议手动在两个终端操作，或安装 lrzsz 后重跑")
    return 0


if __name__ == '__main__':
    sys.exit(main())
