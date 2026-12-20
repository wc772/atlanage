#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""系统.调用C 与导出侧 f32/f64/16 参数。"""
import ctypes
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CC = Path(os.environ.get("ATL_CC", str(ROOT / "AT-V2.exe")))
OUT = ROOT / "temp" / "dll_phase2"
SRC = ROOT / "测试" / "dll"


def run(argv, cwd=None, **kw):
    return subprocess.run([str(x) for x in argv], cwd=cwd or ROOT, capture_output=True, **kw)


def compile_at(mode, src, out):
    r = run([CC, mode, src, "-out=" + str(out)], timeout=300)
    if r.returncode != 0 or not out.exists():
        sys.stderr.write((r.stderr or b"").decode("utf-8", "replace")[-3000:])
        raise SystemExit("编译失败: %s %s" % (mode, src))


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    ffdll = OUT / "atfloat.dll"
    ffiexe = OUT / "atffi.exe"
    orig = OUT / "origbasic.dll"
    proxy = OUT / "atproxy.dll"
    compile_at("-dll", SRC / "浮点导出.at", ffdll)
    compile_at("-exe", SRC / "FFI调用.at", ffiexe)
    compile_at("-dll", SRC / "基础.at", orig)
    r = run([CC, "-dll", "-proxy=" + str(orig), SRC / "代理.at", "-out=" + str(proxy)], timeout=300)
    if r.returncode != 0 or not proxy.exists():
        sys.stderr.write((r.stderr or b"").decode("utf-8", "replace")[-3000:])
        raise SystemExit("自动代理编译失败")

    d = ctypes.WinDLL(str(ffdll))
    d.ATAddD.argtypes = [ctypes.c_double, ctypes.c_double]
    d.ATAddD.restype = ctypes.c_double
    d.ATMulF.argtypes = [ctypes.c_float, ctypes.c_float]
    d.ATMulF.restype = ctypes.c_float
    d.ATSum16.argtypes = [ctypes.c_int64] * 16
    d.ATSum16.restype = ctypes.c_int64
    assert abs(d.ATAddD(1.25, 2.5) - 3.75) < 1e-9
    assert abs(d.ATMulF(1.5, 2.0) - 3.0) < 1e-6
    assert d.ATSum16(*range(1, 17)) == 136
    print("export f64/f32/16 OK")

    # 自动代理：覆盖 ATAdd，转发 ATMul/ATSeven。
    ctypes.WinDLL(str(orig))
    p = ctypes.WinDLL(str(proxy))
    for name in ("ATAdd", "ATMul", "ATSeven"):
        fn = getattr(p, name)
        fn.restype = ctypes.c_int64
    p.ATAdd.argtypes = [ctypes.c_int64, ctypes.c_int64]
    p.ATMul.argtypes = [ctypes.c_int64, ctypes.c_int64]
    p.ATSeven.argtypes = [ctypes.c_int64]
    assert p.ATAdd(1, 2) == 103
    assert p.ATMul(6, 7) == 42
    assert p.ATSeven(41) == 42
    k = ctypes.WinDLL("kernel32")
    k.GetProcAddress.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    k.GetProcAddress.restype = ctypes.c_void_p
    h = ctypes.cast(p._handle, ctypes.c_void_p)
    f7 = ctypes.CFUNCTYPE(ctypes.c_int64, ctypes.c_int64)(k.GetProcAddress(h, ctypes.c_void_p(7)))
    f8 = ctypes.CFUNCTYPE(ctypes.c_int64, ctypes.c_int64, ctypes.c_int64)(k.GetProcAddress(h, ctypes.c_void_p(8)))
    assert f7(41) == 42
    assert f8(10, 20) == 130
    print("auto proxy by-name OK")

    r = run([ffiexe], cwd=OUT, timeout=60)
    text = (r.stdout or b"").decode("utf-8", "replace")
    if r.returncode != 0 or "FFI_RC=0" not in text:
        sys.stderr.write(text)
        sys.stderr.write((r.stderr or b"").decode("utf-8", "replace"))
        raise SystemExit("系统.调用C 失败")
    print(text.strip())
    print("PHASE2_FFI_OK")


if __name__ == "__main__":
    main()
