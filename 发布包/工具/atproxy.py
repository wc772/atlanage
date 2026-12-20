#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""扫描 PE32+ 原 DLL 的导出表，输出 AT 的 导出转发 声明。"""
import os
import struct
import sys


def main():
    if len(sys.argv) != 2:
        sys.stderr.write("用法: python 工具/atproxy.py 原DLL.dll\n")
        return 2
    path = sys.argv[1]
    data = open(path, "rb").read()
    if len(data) < 0x40 or data[:2] != b"MZ":
        sys.stderr.write("不是 PE 文件: %s\n" % path)
        return 3
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    if data[pe:pe + 4] != b"PE\0\0":
        sys.stderr.write("缺少 PE 签名: %s\n" % path)
        return 3
    nsec, = struct.unpack_from("<H", data, pe + 6)
    opt_size, = struct.unpack_from("<H", data, pe + 20)
    opt = pe + 24
    if struct.unpack_from("<H", data, opt)[0] != 0x20B:
        sys.stderr.write("只支持 PE32+ (x64): %s\n" % path)
        return 4
    sec = opt + opt_size

    def rva_to_off(rva):
        for i in range(nsec):
            sh = sec + i * 40
            vsz, va, rsz, raw = struct.unpack_from("<IIII", data, sh + 8)
            if va <= rva < va + max(vsz, rsz):
                return raw + (rva - va)
        raise ValueError("RVA 0x%X 无法映射" % rva)

    exp_rva, exp_size = struct.unpack_from("<II", data, opt + 112)
    if not exp_rva or not exp_size:
        sys.stderr.write("原 DLL 没有导出表: %s\n" % path)
        return 5
    exp = rva_to_off(exp_rva)
    base, nfunc, nname = struct.unpack_from("<III", data, exp + 16)
    af, an, ao = struct.unpack_from("<III", data, exp + 28)
    af_off, an_off, ao_off = rva_to_off(af), rva_to_off(an), rva_to_off(ao)

    named = {}
    for i in range(nname):
        nrva, = struct.unpack_from("<I", data, an_off + i * 4)
        ordidx, = struct.unpack_from("<H", data, ao_off + i * 2)
        noff = rva_to_off(nrva)
        end = data.index(b"\0", noff)
        name = data[noff:end].decode("ascii", "replace")
        named[base + ordidx] = name

    dllbase = os.path.basename(path)
    for ordi, name in sorted(named.items()):
        print('导出转发("%s", 序号=%d, "%s!%s");' % (name, ordi, dllbase, name))
    for idx in range(nfunc):
        ordv = base + idx
        if ordv in named:
            continue
        addr, = struct.unpack_from("<I", data, af_off + idx * 4)
        if addr == 0:
            continue
        print('导出转发(序号=%d, "%s!#%d");' % (ordv, dllbase, ordv))
    return 0


if __name__ == "__main__":
    sys.exit(main())
