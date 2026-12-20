#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""检查 AUI3 工程清单、构建产物和资源。"""
from __future__ import annotations

import ctypes
import json
import os
import shutil
import struct
import subprocess
import sys
from ctypes import wintypes

ROOT = os.path.dirname(os.path.abspath(__file__))
PROJ = os.path.join(ROOT, "测试", "AUI3v11", "工程")
MAN = os.path.join(PROJ, "工程.json")
OUT = os.path.join(PROJ, "_out", "AUI3Build.exe")
TMP = os.path.join(ROOT, "_T2", "v11_build")
RT_RCDATA = 10
RT_GROUP_ICON = 14


def build(man):
    cp = subprocess.run([sys.executable, os.path.join(ROOT, "aui3_build.py"), man],
                        cwd=ROOT, capture_output=True, text=True,
                        encoding="utf-8", errors="replace", timeout=300)
    return cp


def file_version(path):
    ver = ctypes.WinDLL("version", use_last_error=True)
    ver.GetFileVersionInfoSizeW.argtypes = [wintypes.LPCWSTR, ctypes.POINTER(wintypes.DWORD)]
    ver.GetFileVersionInfoSizeW.restype = wintypes.DWORD
    size = ver.GetFileVersionInfoSizeW(path, None)
    if not size:
        return None
    buf = ctypes.create_string_buffer(size)
    ver.GetFileVersionInfoW.argtypes = [wintypes.LPCWSTR, wintypes.DWORD, wintypes.DWORD, wintypes.LPVOID]
    ver.GetFileVersionInfoW.restype = wintypes.BOOL
    ver.VerQueryValueW.argtypes = [wintypes.LPVOID, wintypes.LPCWSTR,
                                   ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(wintypes.UINT)]
    ver.VerQueryValueW.restype = wintypes.BOOL
    if not ver.GetFileVersionInfoW(path, 0, size, buf):
        return None
    p = ctypes.c_void_p()
    n = wintypes.UINT()
    if not ver.VerQueryValueW(buf, "\\", ctypes.byref(p), ctypes.byref(n)) or not p.value:
        return None
    raw = ctypes.string_at(p.value, 52)
    sig, _, fms, fls = struct.unpack("<IIII", raw[:16])
    if sig != 0xFEEF04BD:
        return None
    return f"{fms >> 16}.{fms & 0xFFFF}.{fls >> 16}.{fls & 0xFFFF}"


def has_resource(path, name, rtype):
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.LoadLibraryExW.argtypes = [wintypes.LPCWSTR, wintypes.HANDLE, wintypes.DWORD]
    k32.LoadLibraryExW.restype = wintypes.HMODULE
    k32.FindResourceW.argtypes = [wintypes.HMODULE, wintypes.LPVOID, wintypes.LPVOID]
    k32.FindResourceW.restype = wintypes.HANDLE
    k32.FreeLibrary.argtypes = [wintypes.HMODULE]
    k32.FreeLibrary.restype = wintypes.BOOL
    h = k32.LoadLibraryExW(path, None, 0x2)  # LOAD_LIBRARY_AS_DATAFILE
    if not h:
        return False
    if isinstance(name, str):
        name_p = ctypes.c_wchar_p(name)
    else:
        name_p = ctypes.c_void_p(name)
    r = k32.FindResourceW(h, ctypes.cast(name_p, wintypes.LPVOID), ctypes.c_void_p(rtype))
    ok = bool(r)
    k32.FreeLibrary(h)
    return ok


def has_resource_type(path, rtype):
    """枚举资源类型，确认存在任一命名/ID 项（图标组 ID 可能是 0）。"""
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.LoadLibraryExW.argtypes = [wintypes.LPCWSTR, wintypes.HANDLE, wintypes.DWORD]
    k32.LoadLibraryExW.restype = wintypes.HMODULE
    k32.EnumResourceNamesW.argtypes = [wintypes.HMODULE, wintypes.LPVOID,
                                       wintypes.LPVOID, wintypes.LPARAM]
    k32.EnumResourceNamesW.restype = wintypes.BOOL
    k32.FreeLibrary.argtypes = [wintypes.HMODULE]
    k32.FreeLibrary.restype = wintypes.BOOL
    h = k32.LoadLibraryExW(path, None, 0x2)
    if not h:
        return False
    seen = []

    @ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HMODULE, wintypes.LPVOID,
                        wintypes.LPVOID, wintypes.LPARAM)
    def cb(hm, typ, name, lp):
        seen.append(1)
        return False

    k32.EnumResourceNamesW(h, ctypes.c_void_p(rtype), cb, 0)
    k32.FreeLibrary(h)
    return bool(seen)


def main() -> int:
    ok = True
    cp = build(MAN)
    print(cp.stdout.strip())
    if cp.returncode != 0:
        print(cp.stderr)
        return 1
    checks = []
    checks.append(("输出存在", os.path.isfile(OUT)))
    checks.append(("版本=1.1.0.0", file_version(OUT) == "1.1.0.0"))
    checks.append(("图标资源", has_resource_type(OUT, RT_GROUP_ICON)))
    checks.append(("字体RCDATA", has_resource(OUT, "AUI3FONT0", RT_RCDATA)))
    checks.append(("字体名表", has_resource(OUT, "AUI3FONTNAMES", RT_RCDATA)))
    rp = subprocess.run([OUT], cwd=ROOT, capture_output=True, text=True,
                        encoding="utf-8", errors="replace", timeout=30)
    out = (rp.stdout or "") + (rp.stderr or "")
    checks.append(("嵌入字体运行", "字体=Noto Sans SC" in out))
    for name, passed in checks:
        print(f"{'OK ' if passed else 'FAIL'} {name}")
        ok = ok and passed

    # 负向：坏 JSON / 缺 entry / 坏版本
    os.makedirs(TMP, exist_ok=True)
    bad = os.path.join(TMP, "bad.json")
    with open(bad, "w", encoding="utf-8") as fh:
        fh.write("{ not json")
    r = build(bad)
    neg1 = r.returncode != 0 and "AUI3-0901" in (r.stdout + r.stderr)
    with open(bad, "w", encoding="utf-8") as fh:
        json.dump({"name": "x", "version": "1.1", "entry": "no.at"}, fh)
    r = build(bad)
    neg2 = r.returncode != 0 and "AUI3-0902" in (r.stdout + r.stderr)
    print(f"{'OK ' if neg1 else 'FAIL'} 坏JSON -> 0901")
    print(f"{'OK ' if neg2 else 'FAIL'} 坏版本/缺入口 -> 0902")
    ok = ok and neg1 and neg2
    print("AUI3_V11_BUILD", "OK" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
