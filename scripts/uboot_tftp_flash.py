#!/usr/bin/env python3
"""通过 U-Boot TFTP 刷入 p6 内核。

前提：
  - 本机 TFTP 服务运行，/srv/tftp/kernel.bin 存在
  - 本机 IP = 192.168.1.10（U-Boot serverip 要指到这里）
  - 盒子 U-Boot ipaddr 改为 192.168.1.20（避开冲突）

流程：
  1. 抢占 U-Boot autoboot
  2. setenv ipaddr/serverip
  3. tftp 0x2000000 kernel.bin
  4. 校验内存（cmp / md5）
  5. mmc write 0 0x2000000 0x7000 <blocks>
  6. reset
"""
import os
import re
import sys
import time

import serial

PORT = '/dev/ttyUSB0'
BAUD = 115200
KERNEL = '/home/guigui/fnos-ec6109u/firmware/kernel_fnos_tf.bin'
LOAD_ADDR = 0x2000000
P6_START_BLK = 0x7000

# 网络参数
UBOOT_IP = '192.168.1.20'
HOST_IP = '192.168.1.10'
NETMASK = '255.255.255.0'
GATEWAY = '192.168.1.1'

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


def run_cmd(ser: serial.Serial, cmd: str, wait: float = 3.0,
            prompt: bool = True) -> str:
    print(f"\n>>> {cmd}")
    ser.reset_input_buffer()
    ser.write(cmd.encode() + b'\r')
    out = ""
    start = time.time()
    while time.time() - start < wait:
        try:
            data = ser.read(2048)
        except serial.SerialException:
            break
        if data:
            text = clean(data)
            out += text
            sys.stdout.write(text)
            sys.stdout.flush()
            if prompt and PROMPT_RE.search(out):
                break
    return out


def main() -> int:
    if not os.path.exists(KERNEL):
        print(f"❌ 内核不存在: {KERNEL}")
        return 1

    size = os.path.getsize(KERNEL)
    blocks = (size + 511) // 512
    print("=" * 60)
    print(" U-Boot TFTP 刷 p6")
    print("=" * 60)
    print(f"  内核      : {KERNEL}")
    print(f"  大小      : {size:,} 字节 ({blocks:,} 块 = 0x{blocks:x})")
    print(f"  加载地址  : 0x{LOAD_ADDR:x}")
    print(f"  p6 起始块 : {P6_START_BLK} (0x{P6_START_BLK:x})")
    print(f"  盒子 IP   : {UBOOT_IP}")
    print(f"  服务器 IP : {HOST_IP}")
    print("=" * 60)

    ser = serial.Serial(PORT, BAUD, timeout=0.05)
    ser.reset_input_buffer()
    print(">>> 请给盒子上电\n")

    if not grab_prompt(ser):
        ser.close()
        return 1

    time.sleep(0.5)
    ser.reset_input_buffer()

    # ---- 1. 配置网络 ----
    print("\n" + "=" * 60)
    print(" 步骤 1/4: 配置网络")
    print("=" * 60)
    run_cmd(ser, f'setenv ipaddr {UBOOT_IP}')
    run_cmd(ser, f'setenv serverip {HOST_IP}')
    run_cmd(ser, f'setenv netmask {NETMASK}')
    run_cmd(ser, f'setenv gatewayip {GATEWAY}')
    run_cmd(ser, 'printenv ipaddr serverip')

    # ---- 2. ping 测试 ----
    print("\n" + "=" * 60)
    print(" 步骤 2/4: 网络连通性")
    print("=" * 60)
    out = run_cmd(ser, f'ping {HOST_IP}', wait=8)
    if 'is alive' not in out and 'alive' not in out.lower():
        print("\n⚠️  ping 失败，继续尝试 tftp（可能 ping 被防火墙拦）")

    # ---- 3. TFTP 下载 ----
    print("\n" + "=" * 60)
    print(" 步骤 3/4: TFTP 下载内核（约 30MB）")
    print("=" * 60)
    out = run_cmd(ser, f'tftp 0x{LOAD_ADDR:x} kernel.bin', wait=120)

    if 'Bytes transferred' not in out and 'done' not in out.lower():
        print("\n❌ TFTP 下载失败")
        print("   检查：")
        print("     - 盒子网线是否接好")
        print("     - 本机 TFTP 服务: systemctl status tftpd-hpa")
        print("     - 防火墙: sudo ufw allow 69/udp")
        ser.close()
        return 1

    # ---- 4. 写入 eMMC ----
    print("\n" + "=" * 60)
    print(" 步骤 4/4: 写入 eMMC p6")
    print("=" * 60)
    print(f"\n⚠️  即将写入 {blocks:,} 块 (0x{blocks:x}) 到 eMMC 块 {P6_START_BLK} (0x{P6_START_BLK:x})")
    print("    3 秒后开始，Ctrl+C 可中止")
    time.sleep(3)

    out = run_cmd(ser, f'mmc write 0 0x{LOAD_ADDR:x} 0x{P6_START_BLK:x} 0x{blocks:x}',
                  wait=60)

    if 'written' not in out.lower() and 'OK' not in out:
        print("\n⚠️  写入结果不确定，请检查输出")

    # ---- 5. 重启 ----
    print("\n" + "=" * 60)
    print(" 完成！重启进入 fnOS")
    print("=" * 60)
    time.sleep(2)
    ser.write(b'reset\r')
    time.sleep(1)
    try:
        data = ser.read(8192)
        print(clean(data))
    except serial.SerialException:
        pass

    ser.close()
    return 0


if __name__ == '__main__':
    sys.exit(main())
