#!/usr/bin/env python3
"""组装 ec6109u (Hi3798MV200) 内核分区镜像 p6。

结构（来自原厂 kernel_GOOD.bin 逆向）：
  0x0000  0x70      Hisilicon 外层头 (magic 0xaa640001)
  0x0070  0x7038    BL31 / TF-A (28728 B)，其后零填充到 0x70a8
  0x70a8  ...       uImage (BL33, 含 relocate stub + Image + DTB)

用法: python3 mkimg.py [输出路径]
"""
from __future__ import annotations

import os
import struct
import subprocess
import sys
import zipfile

TREE = '/home/guigui/mainline-work/kernel-tree'
FACTORY_ZIP = '/home/guigui/usbflash-debian11.zip'
PART_SIZE = 41943040          # p6 = 40MB
DEFAULT_OUT = '/home/guigui/mainline-work/mainline_netcon.bin'

PAYLOAD_OFF = 0x70A8          # Hisilicon 头 + BL31 之后
OUTER_MAGIC = 0xAA640001
UIMAGE_MAGIC = 0x27051956
LOAD_ADDR = 0x2000000
# 回到厂商原值 0x80000（与已知能让内核执行的构建一致）。
# 曾按 booting.rst 要求改成 2MB 对齐的 0x200000，结果内核完全不执行，
# 故回退为厂商行为；stub 自身链接在 TEXT_OFFSET - 0x5000。
TEXT_OFFSET = 0x80000
RELOC_START = TEXT_OFFSET - 0x5000
RELOC_LIMIT = 0x5000
# relocate 时 Image 源数据在内存中的真实起点：
#   uImage payload 起于 LOAD_ADDR，Image 相对 reloc_start 偏移 (image_start-reloc_start)
IMAGE_SRC = 0x2001480
# Image 搬到 TEXT_OFFSET 后的末尾不得触到源数据，否则 memmove 会边写边毁源。
IMAGE_SIZE_LIMIT = IMAGE_SRC - TEXT_OFFSET


class BuildError(RuntimeError):
    """镜像自检失败——绝不允许带着坏镜像去刷机。"""


def read_file(path: str) -> bytes:
    try:
        with open(path, 'rb') as fh:
            return fh.read()
    except OSError as exc:
        raise BuildError(f'无法读取 {path}: {exc}') from exc


def read_from_zip(zip_path: str, member: str) -> bytes:
    try:
        with zipfile.ZipFile(zip_path) as zf:
            return zf.read(member)
    except (OSError, KeyError, zipfile.BadZipFile) as exc:
        raise BuildError(f'无法从 {zip_path} 读取 {member}: {exc}') from exc


def require(cond: bool, msg: str) -> None:
    """显式校验；assert 在 python -O 下会被剥离，绝不能用于刷机前检查。"""
    if not cond:
        raise BuildError(msg)


def md5_of(path: str) -> str:
    try:
        res = subprocess.run(
            ['md5sum', path], capture_output=True, text=True, check=True, timeout=60
        )
    except (OSError, subprocess.SubprocessError) as exc:
        raise BuildError(f'md5sum 失败: {exc}') from exc
    return res.stdout.split()[0]


def build(out_path: str = DEFAULT_OUT) -> str:
    uimg_path = f'{TREE}/arch/arm64/boot/uImage'
    if not os.path.exists(uimg_path):
        raise BuildError(f'缺少 {uimg_path}，请先编译 uImage')

    uimg = read_file(uimg_path)
    base = bytearray(read_from_zip(FACTORY_ZIP, 'mv200/hi_kernel.bin'))

    require(len(uimg) >= 64, f'uImage 过小 ({len(uimg)} 字节)')
    require(struct.unpack_from('<I', base, 0x48)[0] == PAYLOAD_OFF,
            '原厂镜像 payload 偏移不是 0x70a8，布局假设已失效')

    new = bytearray(base[:PAYLOAD_OFF] + uimg)
    struct.pack_into('<I', new, 0x50, len(uimg))    # uImage 长度字段
    struct.pack_into('<I', new, 0x70, len(new))     # 总长度字段

    # ---- 自检 ----
    require(struct.unpack_from('<I', new, 0x00)[0] == OUTER_MAGIC,
            '外层 magic 0xaa640001 丢失')
    require(struct.unpack_from('>I', new, PAYLOAD_OFF)[0] == UIMAGE_MAGIC,
            f'uImage magic 错误: 0x{struct.unpack_from(">I", new, PAYLOAD_OFF)[0]:08x}')

    load = struct.unpack_from('>I', new, PAYLOAD_OFF + 0x10)[0]
    entry = struct.unpack_from('>I', new, PAYLOAD_OFF + 0x14)[0]
    data_size = struct.unpack_from('>I', new, PAYLOAD_OFF + 0x0C)[0]
    require(load == LOAD_ADDR, f'load addr 0x{load:x} != 0x{LOAD_ADDR:x}')
    require(entry == LOAD_ADDR, f'entry point 0x{entry:x} != 0x{LOAD_ADDR:x}')
    require(len(new) <= PART_SIZE,
            f'镜像 {len(new):,} 字节超出 p6 分区 {PART_SIZE:,}')

    payload = new[PAYLOAD_OFF + 0x40:]              # 跳过 uImage 64 字节头
    reloc_start = struct.unpack_from('<I', payload, 0x14)[0]
    reloc_end = struct.unpack_from('<I', payload, 0x18)[0]
    text_off = struct.unpack_from('<I', payload, 0x20)[0]
    image_start = struct.unpack_from('<I', payload, 0x04)[0]
    image_end = struct.unpack_from('<I', payload, 0x08)[0]
    image_size = image_end - image_start

    require(image_size <= IMAGE_SIZE_LIMIT,
            f'内核 Image {image_size:,} 字节超出重定位上限 {IMAGE_SIZE_LIMIT:,}\n'
            f'        搬到 0x{TEXT_OFFSET:x} 后将触及源数据区 0x{IMAGE_SRC:x}，'
            f'memmove 会写坏自身。需裁剪 config 至少 '
            f'{image_size - IMAGE_SIZE_LIMIT:,} 字节。')
    require(reloc_start == RELOC_START,
            f'reloc_start=0x{reloc_start:x} (应为 0x{RELOC_START:x})')
    require(reloc_end > reloc_start, 'reloc 区结束地址小于起始地址')
    require(reloc_end - reloc_start < RELOC_LIMIT,
            f'reloc 区 {reloc_end - reloc_start} 字节超过 0x{RELOC_LIMIT:x} 限制')
    require(text_off == TEXT_OFFSET,
            f'text_offset=0x{text_off:x} (应为 0x{TEXT_OFFSET:x})')

    try:
        with open(out_path, 'wb') as fh:
            fh.write(new)
    except OSError as exc:
        raise BuildError(f'无法写入 {out_path}: {exc}') from exc

    md5 = md5_of(out_path)
    print(f'镜像: {out_path}')
    print(f'  大小    : {len(new):,} / {PART_SIZE:,}  '
          f'(余量 {PART_SIZE - len(new):,})')
    print(f'  MD5     : {md5}')
    print(f'  uImage  : {len(uimg):,}  data_size={data_size:,}  '
          f'load=ep=0x{load:x}')
    print(f'  Image   : {image_size:,} / {IMAGE_SIZE_LIMIT:,}  '
          f'(余量 {IMAGE_SIZE_LIMIT - image_size:,})')
    print(f'  stub    : reloc 0x{reloc_start:x}-0x{reloc_end:x}  '
          f'text_offset=0x{text_off:x}')
    print(f'  分区尾部剩余 {PART_SIZE - len(new):,} 字节未写入（原有内容保留）')
    return md5


def main(argv: list[str]) -> int:
    out = argv[1] if len(argv) > 1 else DEFAULT_OUT
    try:
        build(out)
    except BuildError as exc:
        print(f'构建失败: {exc}', file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    raise SystemExit(main(sys.argv))
