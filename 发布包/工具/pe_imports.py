#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""pe_imports.py — 读 PE 导入表（零依赖，PE32 / PE32+ 都支持）。

为什么要有这个工具：
    「产物到底依赖不依赖 gdi32」不能靠数 C 代码，只能数**产物的导入表**。
    数代码会漏掉 __declspec(dllimport) 声明与链接行的差异；
    导入表是最终事实。

用法：
    python 工具/pe_imports.py AUI3能力总览.exe
    python 工具/pe_imports.py AUI3能力总览.exe --dll gdi32.dll
    python 工具/pe_imports.py AUI3能力总览.exe --json

退出码：0 = 解析成功；2 = 不是合法 PE。
"""
import json
import os
import struct
import sys

GDI_BUCKETS = {
    "A 字形/文本": [
        "CreateFontW", "TextOutW", "GetTextExtentPoint32W",
        "GetTextMetricsW", "SetBkMode", "SetTextColor",
    ],
    "B DIB/DC 生命周期": [
        "CreateCompatibleDC", "CreateDIBSection", "SelectObject",
        "DeleteObject", "DeleteDC",
    ],
    "C 呈现": ["StretchDIBits"],
    "D GL 窗口绑定": ["ChoosePixelFormat", "SetPixelFormat", "SwapBuffers"],
}


class PE(object):
    def __init__(self, data):
        self.b = data
        if data[:2] != b"MZ":
            raise ValueError("不是 MZ")
        self.e_lfanew = self.u32(0x3C)
        if self.b[self.e_lfanew:self.e_lfanew + 4] != b"PE\0\0":
            raise ValueError("不是 PE 签名")
        coff = self.e_lfanew + 4
        self.nsec = self.u16(coff + 2)
        opt_size = self.u16(coff + 16)
        self.opt = coff + 20
        magic = self.u16(self.opt)
        if magic == 0x20B:
            self.is64, self.image_base = True, self.u64(self.opt + 24)
        elif magic == 0x10B:
            self.is64, self.image_base = False, self.u32(self.opt + 28)
        else:
            raise ValueError("未知 optional header magic 0x%X" % magic)
        self.dd = self.opt + (112 if self.is64 else 96)
        sec = self.opt + opt_size
        self.secs = []
        for i in range(self.nsec):
            o = sec + i * 40
            self.secs.append((
                self.u32(o + 12),   # VirtualAddress
                self.u32(o + 8),    # VirtualSize
                self.u32(o + 20),   # PointerToRawData
            ))

    def u16(self, o):
        return struct.unpack_from("<H", self.b, o)[0]

    def u32(self, o):
        return struct.unpack_from("<I", self.b, o)[0]

    def u64(self, o):
        return struct.unpack_from("<Q", self.b, o)[0]

    def rva2off(self, rva):
        for va, vsize, raw in self.secs:
            if va <= rva < va + max(vsize, 1):
                return rva - va + raw
        return -1

    def cstr(self, off):
        if off < 0:
            return ""
        end = self.b.find(b"\0", off)
        if end < 0:
            return ""
        return self.b[off:end].decode("ascii", "replace")

    def data_dir(self, idx):
        return struct.unpack_from("<II", self.b, self.dd + idx * 8)

    def imports(self):
        """返回 {dll 小写名: [函数名 或 '#序号']}，保持出现顺序。"""
        rva, size = self.data_dir(1)          # [1] = Import Directory
        out = {}
        if rva == 0:
            return out
        off = self.rva2off(rva)
        if off < 0:
            return out
        i = 0
        while True:
            d = off + i * 20
            if d + 20 > len(self.b):
                break
            orig, _ts, _fwd, name_rva, ft = struct.unpack_from("<IIIII", self.b, d)
            if orig == 0 and name_rva == 0 and ft == 0:
                break
            dll = self.cstr(self.rva2off(name_rva))
            names = []
            thunk = self.rva2off(orig or ft)
            ord_flag = 1 << 63 if self.is64 else 1 << 31
            step = 8 if self.is64 else 4
            while thunk > 0 and thunk + step <= len(self.b):
                v = self.u64(thunk) if self.is64 else self.u32(thunk)
                if v == 0:
                    break
                if v & ord_flag:
                    names.append("#%d" % (v & 0xFFFF))
                else:
                    hint = self.rva2off(v & 0x7FFFFFFF)
                    names.append(self.cstr(hint + 2) if hint >= 0 else "?")
                thunk += step
                if len(names) > 20000:
                    break
            out[dll.lower()] = names
            i += 1
            if i > 512:
                break
        return out


def load(path):
    with open(path, "rb") as fh:
        return PE(fh.read())


def main(argv):
    if not argv or argv[0] in ("-h", "--help"):
        print(__doc__)
        return 0
    path = argv[0]
    want = None
    as_json = "--json" in argv
    if "--dll" in argv:
        k = argv.index("--dll")
        if k + 1 < len(argv):
            want = argv[k + 1].lower()
    if not os.path.isfile(path):
        print("找不到文件: %s" % path)
        return 2
    try:
        pe = load(path)
        imps = pe.imports()
    except ValueError as e:
        print("解析失败: %s" % e)
        return 2

    if as_json:
        print(json.dumps(imps, ensure_ascii=False, indent=2))
        return 0

    print("FILE : %s" % os.path.basename(path))
    print("ARCH : %s" % ("PE32+ / x64" if pe.is64 else "PE32 / x86"))
    print()
    if want:
        names = imps.get(want, [])
        print("%s 共 %d 个导入:" % (want, len(names)))
        for n in names:
            bucket = ""
            for bname, syms in GDI_BUCKETS.items():
                if n in syms:
                    bucket = "  ← " + bname
                    break
            print("  %-26s%s" % (n, bucket))
        return 0

    print("%-22s %s" % ("DLL", "导入函数数"))
    print("%-22s %s" % ("-" * 22, "-" * 10))
    for dll, names in sorted(imps.items(), key=lambda kv: -len(kv[1])):
        mark = "  ** GDI **" if dll.startswith("gdi32") else ""
        print("%-22s %5d%s" % (dll, len(names), mark))
    gdi = imps.get("gdi32.dll", [])
    print()
    print("gdi32 导入条数 = %d" % len(gdi))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
