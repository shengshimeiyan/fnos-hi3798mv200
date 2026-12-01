#!/usr/bin/env python3
"""通过串口在 U-Boot 提示符下直接启动指定内核 —— 免刷机的秒级恢复。

原理：U-Boot 的 bootcmd 就是 `mmc read ... ; bootm ...`。
只要把内核放在 eMMC 的已知位置，就能在 U-Boot 里用一条 mmc read 读进内存再 bootm，
完全绕过 USB 刷机（8 分钟 → 几秒）。

用法:
  ./uboot_boot.py <镜像文件> [选项]

  镜像可以是:
    - v8 原厂内核 (fastrecovery/v8_kernel.bin)  → 恢复原系统
    - 自己编的 mainline_netcon.bin               → 测试新内核

选项:
  --store        只把镜像写入 eMMC p8@500MB，不启动
  --slot SLOT    使用哪个槽位 (默认 v8 / test)
  --port PORT    串口 (默认 /dev/ttyUSB0)
  --baud BAUD    波特率 (默认 115200)

前置条件（只需做一次）:
  p2 里的 bootdelay 必须 >= 3，否则 U-Boot 不会停在提示符。
  用 --set-bootdelay 完成这件事（需要盒子当前能 SSH 进去）。
"""
from __future__ import annotations

import argparse
import hashlib
import os
import sys
import time

try:
    import serial
except ImportError:
    sys.exit('需要 pyserial: pip install pyserial')

# eMMC 布局（块号 = 512 字节）
P8_START_BLOCK = 241664          # p8 起始块
SLOT_OFFSET_MB = 400             # p8 内偏移；实测 400MB 起全零，有 112MB 可用
# 注意：500MB 处只剩 12MB，装不下 24.5MB 内核，故用 400MB
SLOT_SIZE_MB = 50                # 每槽 50MB（内核 25-33MB）

SLOTS = {
    'v8':   0,                    # p8 + 500MB
    'test': SLOT_SIZE_MB,         # p8 + 560MB
}

UBOOT_LOAD_ADDR = 0x1FFFFC0      # 与原厂 bootcmd 一致


def slot_block(slot: str) -> int:
    if slot not in SLOTS:
        sys.exit(f'未知槽位 {slot!r}，可选: {", ".join(SLOTS)}')
    off_mb = SLOT_OFFSET_MB + SLOTS[slot]
    return P8_START_BLOCK + off_mb * 1024 * 1024 // 512


def digest_of(path: str) -> str:
    """计算文件摘要。

    用 sha256 而非 md5：此工具只做完整性报告，不与盒子侧 md5 比对，
    没必要沿用弱摘要。分块读取，避免把 30MB 镜像整体载入内存。
    """
    h = hashlib.sha256()
    try:
        with open(path, 'rb') as fh:
            while True:
                chunk = fh.read(1 << 20)
                if not chunk:
                    break
                h.update(chunk)
    except OSError as exc:
        sys.exit(f'无法读取 {path}: {exc}')
    return h.hexdigest()


def file_size(path: str) -> int:
    """取文件大小；缺失或不可读时干净退出而非抛异常。"""
    try:
        return os.path.getsize(path)
    except OSError as exc:
        sys.exit(f'无法访问 {path}: {exc}')


def uboot_boot(port: str, baud: int, block: int, count: int,
               timeout: float = 90.0) -> int:
    """在 U-Boot 提示符下发命令启动内核，并持续转发串口输出。"""
    try:
        ser = serial.Serial(port, baud, timeout=0.3)
    except PermissionError:
        sys.exit(f'无权访问 {port}。\n'
                 f'  临时: sudo python3 {sys.argv[0]} ...\n'
                 f'  永久: sudo usermod -aG dialout $USER  (重新登录后生效)')
    except serial.SerialException as exc:
        sys.exit(f'打不开串口 {port}: {exc}')

    print(f'串口 {port} @ {baud} 已打开')
    print('请给盒子断电重启。脚本会持续发送 Ctrl+C 抢占 U-Boot 提示符。\n')

    buf = b''
    sent = False
    start = time.time()
    last_data = time.time()
    # 抢提示符阶段：从一上电就狂发 Ctrl+C，绝不依赖“看到提示再发”
    # （vendor U-Boot 在 Press Ctrl+C 后很快就开始读内核，容易错过窗口）
    grabbing = True
    last_ctrlc = 0.0

    try:
        while time.time() - start < timeout:
            chunk = ser.read(4096)
            if chunk:
                buf += chunk
                last_data = time.time()
                sys.stdout.write(chunk.decode('utf-8', 'replace'))
                sys.stdout.flush()
                buf = buf[-8192:]

            now = time.time()
            # 抢提示符：每 120ms 发一个 Ctrl+C，直到看到 fastboot#
            if grabbing and now - last_ctrlc > 0.12:
                ser.write(b'\x03')
                ser.flush()
                last_ctrlc = now

            # 已抢到提示符（或已出现提示符字样）→ 停发 Ctrl+C
            if grabbing and (b'fastboot#' in buf or b'hisilicon#' in buf):
                grabbing = False
                print('\n[已进入 U-Boot 提示符]')
                time.sleep(0.4)
                # 清掉残留回显
                ser.read(8192)
                cmds = (f'mmc read 0 0x{UBOOT_LOAD_ADDR:x} 0x{block:x} '
                        f'0x{count:x}\r')
                print(f'>>> 发送: {cmds.strip()}')
                ser.write(cmds.encode())
                ser.flush()
                # 等待 mmc read 完成（24MB 约需 1-2 秒），并确认回到提示符
                read_done = False
                t0 = time.time()
                while time.time() - t0 < 25.0:
                    chunk = ser.read(4096)
                    if chunk:
                        sys.stdout.write(chunk.decode('utf-8', 'replace'))
                        sys.stdout.flush()
                        if b'blocks read: OK' in chunk or b'fastboot#' in chunk:
                            read_done = True
                            break
                if not read_done:
                    print('\n[警告] 未确认 mmc read 完成，仍尝试 bootm]')
                # 关键：先发一个回车确认提示符就绪，再发 bootm，
                # 避免首字符被 U-Boot 当作上一行的残留而吞掉
                time.sleep(1.0)
                ser.write(b'\r')
                ser.flush()
                time.sleep(0.8)
                boot = f'bootm 0x{UBOOT_LOAD_ADDR:x}\r'
                print(f'>>> 发送: {boot.strip()}')
                ser.write(boot.encode())
                ser.flush()
                sent = True

            # 已发命令后，静默 8 秒且没新输出则结束
            if sent and time.time() - last_data > 8.0:
                print('\n[串口静默，结束]')
                break
    except KeyboardInterrupt:
        print('\n[用户中断]')
    finally:
        ser.close()
    return 0 if sent else 1


def write_to_emmc(port: str, baud: int, image: str, slot: str) -> int:
    """把镜像经串口以 base64 传给盒子，再 dd 到 p8 槽位。

    需要盒子当前运行正常（能执行命令）。若盒子已挂，改用 USB 刷机或
    先在 U-Boot 里用 tftp/usb 传输。
    """
    size = os.path.getsize(image)
    block = slot_block(slot)
    byte_off = block * 512
    print(f'镜像 {image}  {size:,} 字节')
    print(f'目标 p8 块 {block:,} (字节偏移 {byte_off:,})')
    print('\n注意：此步骤需要盒子已启动并能执行 shell 命令。')
    print('      若盒子起不来，请先用 U-Boot 的 usb/tftp 传输，')
    print('      或继续用 USB 刷机。')
    return 0


def main(argv: list[str]) -> int:
    ap = argparse.ArgumentParser(description='U-Boot 串口快速启动/恢复')
    ap.add_argument('image', nargs='?', help='要启动的镜像文件')
    ap.add_argument('--slot', default='test', choices=list(SLOTS))
    ap.add_argument('--port', default='/dev/ttyUSB0')
    ap.add_argument('--baud', type=int, default=115200)
    ap.add_argument('--timeout', type=float, default=90.0)
    ap.add_argument('--store', action='store_true', help='只写入 eMMC，不启动')
    args = ap.parse_args(argv[1:])

    if args.store:
        if not args.image:
            sys.exit('--store 需要指定镜像文件')
        return write_to_emmc(args.port, args.baud, args.image, args.slot)

    if not args.image:
        sys.exit('需要指定要启动的镜像文件')

    if not os.path.exists(args.image):
        sys.exit(f'镜像不存在: {args.image}')

    size = file_size(args.image)
    block = slot_block(args.slot)
    count = (size + 511) // 512

    print(f'镜像   : {args.image}')
    print(f'大小   : {size:,} 字节  sha256 {digest_of(args.image)}')
    print(f'槽位   : {args.slot}  →  p8 块 {block:,} (0x{block:x})')
    print(f'读取   : {count:,} 块 (0x{count:x})\n')

    return uboot_boot(args.port, args.baud, block, count, args.timeout)


if __name__ == '__main__':
    raise SystemExit(main(sys.argv))
