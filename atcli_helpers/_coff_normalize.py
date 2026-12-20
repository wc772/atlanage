#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""COFF 目标文件规范化 —— 让产物可重现

问题（沙箱复现性校验实测抓出）: nasm 会在 COFF 头 offset 4 写入当前时间戳
  (`TimeDateStamp`)，导致同一输入两次构建的 .obj 逐字节不同（实测差异恰好 1 字节×4）。
  AT-V2.exe 自己的 `-obj` 同样会写时间戳。

做法: 把 TimeDateStamp 归零（微软 /Brepro 的做法）。
  该字段只是调试/构建标识，不参与链接语义；归零后产物完全由输入决定。

用法: python atcli_helpers/_coff_normalize.py <文件.obj> [...]
"""
import sys
import struct

COFF_TIMESTAMP_OFFSET = 4


def normalize(path):
    """返回 (是否改动, 旧时间戳)"""
    with open(path, "r+b") as f:
        head = f.read(20)
        if len(head) < 20:
            return False, None
        machine = struct.unpack_from("<H", head, 0)[0]
        if machine not in (0x8664, 0x14C, 0xAA64):     # x64 / x86 / arm64
            return False, None
        old = struct.unpack_from("<I", head, COFF_TIMESTAMP_OFFSET)[0]
        if old == 0:
            return False, old
        f.seek(COFF_TIMESTAMP_OFFSET)
        f.write(struct.pack("<I", 0))
        return True, old


def main(argv):
    if not argv:
        print(__doc__)
        return 2
    for p in argv:
        try:
            changed, old = normalize(p)
        except OSError as e:
            sys.stderr.write("无法处理 %s: %s\n" % (p, e))
            return 1
        if old is None:
            sys.stderr.write("%s 不是 COFF 目标文件，跳过\n" % p)
            continue
        if changed:
            print("归一化 %s（TimeDateStamp 0x%08X → 0）" % (p, old))
        else:
            print("%s 已是规范形式" % p)
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
