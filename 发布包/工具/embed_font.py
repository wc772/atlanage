#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""往已构建的 exe 里写字体资源（AUI3FONT<n> + AUI3FONTNAMES）。"""
import argparse
import ctypes
import os
import sys
from ctypes import wintypes

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
RT_RCDATA = 10
DEFAULT_FONT = os.path.join(ROOT, "third_party", "fonts", "NotoSansSC-Regular.otf")
DEFAULT_FAMILY = "Noto Sans SC"

_k32 = ctypes.WinDLL("kernel32", use_last_error=True)
_k32.BeginUpdateResourceW.argtypes = [wintypes.LPCWSTR, wintypes.BOOL]
_k32.BeginUpdateResourceW.restype = wintypes.HANDLE
_k32.UpdateResourceW.argtypes = [wintypes.HANDLE, wintypes.LPVOID, wintypes.LPCWSTR,
                                 wintypes.WORD, wintypes.LPVOID, wintypes.DWORD]
_k32.UpdateResourceW.restype = wintypes.BOOL
_k32.EndUpdateResourceW.argtypes = [wintypes.HANDLE, wintypes.BOOL]
_k32.EndUpdateResourceW.restype = wintypes.BOOL
_k32.FindResourceW.argtypes = [wintypes.HMODULE, wintypes.LPVOID, wintypes.LPVOID]
_k32.FindResourceW.restype = wintypes.HANDLE
_k32.LoadLibraryExW.argtypes = [wintypes.LPCWSTR, wintypes.HANDLE, wintypes.DWORD]
_k32.LoadLibraryExW.restype = wintypes.HMODULE


def embed(exe, fonts):
    """fonts: [(path, family), ...]"""
    h = _k32.BeginUpdateResourceW(exe, False)
    if not h:
        raise OSError(ctypes.get_last_error(), "BeginUpdateResource 失败（exe 被占用？）")
    meta = []
    try:
        for i, (fp, family) in enumerate(fonts):
            with open(fp, "rb") as fh:
                data = fh.read()
            name = "AUI3FONT%d" % i
            buf = ctypes.create_string_buffer(data, len(data))
            if not _k32.UpdateResourceW(h, ctypes.c_void_p(RT_RCDATA), name, 0,
                                        ctypes.cast(buf, wintypes.LPVOID), len(data)):
                raise OSError(ctypes.get_last_error(), "UpdateResource %s 失败" % name)
            meta.append("%d\t%s" % (i, family))
        if meta:
            text = ("\n".join(meta) + "\n").encode("utf-8")
            buf = ctypes.create_string_buffer(text, len(text))
            if not _k32.UpdateResourceW(h, ctypes.c_void_p(RT_RCDATA), "AUI3FONTNAMES", 0,
                                        ctypes.cast(buf, wintypes.LPVOID), len(text)):
                raise OSError(ctypes.get_last_error(), "UpdateResource AUI3FONTNAMES 失败")
        if not _k32.EndUpdateResourceW(h, False):
            raise OSError(ctypes.get_last_error(), "EndUpdateResource 失败")
    except Exception:
        _k32.EndUpdateResourceW(h, True)
        raise
    return len(meta)


def has_name_table(exe):
    """检查 exe 里有没有 AUI3FONTNAMES 资源。"""
    try:
        with open(exe, "rb") as fh:
            data = fh.read()
    except OSError:
        return False
    return b"AUI3FONTNAMES".decode("ascii").encode("utf-16-le") in data


SUBSET_CACHE = os.path.join(ROOT, "temp", "NotoSansSC-subset.otf")


def collect_test_chars():
    """收集 测试/示例/标准库 里所有 .at 出现过的字符（+ ASCII）。"""
    chars = set(chr(c) for c in range(0x20, 0x7F))
    for root in ("测试", "示例", "标准库/AUI3"):
        base = os.path.join(ROOT, root)
        for dp, _dn, fs in os.walk(base):
            for f in fs:
                if f.endswith(".at"):
                    try:
                        with open(os.path.join(dp, f), encoding="utf-8", errors="ignore") as fh:
                            chars.update(fh.read())
                    except OSError:
                        pass
    return {c for c in chars if ord(c) >= 0x20}


def ensure_subset(src=None, out=None):
    """生成（或复用）测试用子集字体。"""
    src = src or DEFAULT_FONT
    out = out or SUBSET_CACHE
    if os.path.exists(out) and os.path.getmtime(out) >= os.path.getmtime(src):
        return out
    try:
        from fontTools import subset as _subset
    except Exception:
        return src
    try:
        chars = collect_test_chars()
        os.makedirs(os.path.dirname(out), exist_ok=True)
        txt = out + ".txt"
        with open(txt, "w", encoding="utf-8") as fh:
            fh.write("".join(sorted(chars)))
        _subset.main([src, "--text-file=" + txt, "--output-file=" + out,
                      "--layout-features=", "--no-hinting", "--desubroutinize"])
        if os.path.getsize(out) > 1000:
            return out
    except Exception:
        pass
    return src


def main(argv):
    ap = argparse.ArgumentParser()
    ap.add_argument("exe", nargs="?")
    ap.add_argument("--font", default=None)
    ap.add_argument("--family", default=DEFAULT_FAMILY)
    ap.add_argument("--list", action="store_true")
    ap.add_argument("--ensure-subset", action="store_true")
    ap.add_argument("--full", action="store_true", help="嵌全字体而不是子集")
    a = ap.parse_args(argv)

    if a.ensure_subset:
        p = ensure_subset()
        print("%s  %d B" % (p, os.path.getsize(p) if os.path.isfile(p) else 0))
        return 0

    if not a.exe:
        ap.error("需要 exe 路径")
    if not os.path.isfile(a.exe):
        print("找不到 exe: %s" % a.exe)
        return 1
    if a.list:
        print("%s: AUI3FONTNAMES %s" % (os.path.basename(a.exe),
                                        "有" if has_name_table(a.exe) else "无"))
        return 0
    font = a.font or (DEFAULT_FONT if a.full else ensure_subset())
    if not os.path.isfile(font):
        print("找不到字体: %s" % font)
        return 1
    size = os.path.getsize(a.exe)
    try:
        n = embed(a.exe, [(font, a.family)])
    except OSError as e:
        print("嵌入失败: %s" % (e,))
        return 1
    print("%s: 嵌入 %d 个字体（%s, %s）  %d -> %d B" % (
        os.path.basename(a.exe), n, os.path.basename(font), a.family,
        size, os.path.getsize(a.exe)))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
