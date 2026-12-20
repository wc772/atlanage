#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""f32 类型、内部调用、64 位字面量、全局对象与显式整数语义回归。"""
import ctypes
import math
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CC = Path(os.environ.get("ATL_CC", str(ROOT / "AT-V2.exe")))
OUT = ROOT / "temp" / "dll_fixes"
SRC = ROOT / "测试" / "dll" / "修复回归.at"
DLL = OUT / "atfixes.dll"


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    r = subprocess.run([str(CC), "-dll", str(SRC), "-out=" + str(DLL)],
                       cwd=ROOT, capture_output=True, timeout=300)
    if r.returncode != 0 or not DLL.exists():
        sys.stderr.write((r.stderr or b"").decode("utf-8", "replace")[-3000:])
        raise SystemExit("修复回归 DLL 编译失败")

    d = ctypes.WinDLL(str(DLL))
    d.FIX_F32Internal.argtypes = [ctypes.c_int64]
    d.FIX_F32Internal.restype = ctypes.c_float
    d.FIX_F64FromInt.argtypes = [ctypes.c_int32]
    d.FIX_F64FromInt.restype = ctypes.c_double
    d.FIX_Lit64.restype = ctypes.c_int64
    d.FIX_Cmp64.restype = ctypes.c_int32
    d.FIX_Global.restype = ctypes.c_double
    d.FIX_WrapAdd.argtypes = [ctypes.c_int64]
    d.FIX_WrapAdd.restype = ctypes.c_int64
    d.FIX_Ashr.argtypes = [ctypes.c_int64, ctypes.c_int64]
    d.FIX_Ashr.restype = ctypes.c_int64
    d.FIX_SignedMod.argtypes = [ctypes.c_int64, ctypes.c_int64]
    d.FIX_SignedMod.restype = ctypes.c_int64
    d.FIX_Mixed.argtypes = [ctypes.c_double, ctypes.c_int32,
                            ctypes.c_double, ctypes.c_int32]
    d.FIX_Mixed.restype = ctypes.c_double
    d.FIX_Literal.restype = ctypes.c_double
    d.FIX_F32Round.argtypes = [ctypes.c_double]
    d.FIX_F32Round.restype = ctypes.c_float
    d.FIX_F32Bits.argtypes = [ctypes.c_float]
    d.FIX_F32Bits.restype = ctypes.c_uint32
    d.FIX_F32FromBits.argtypes = [ctypes.c_uint32]
    d.FIX_F32FromBits.restype = ctypes.c_float

    assert d.FIX_F32Internal(7) == 8.0
    assert d.FIX_F64FromInt(3) == 2147483651.0
    assert d.FIX_Lit64() == 281474976710655
    assert d.FIX_Cmp64() == 1
    assert d.FIX_Global() == 3.75
    assert d.FIX_WrapAdd(0x7FFFFFFFFFFFFFFF) == -0x7FFFFFFFFFFFFFFF
    assert d.FIX_Ashr(-8, 2) == -2
    assert d.FIX_SignedMod(-7, 3) == -1
    assert d.FIX_Mixed(1.5, 2, 3.5, 4) == 11.0
    assert d.FIX_Literal() == float("1.7320508075688772")
    assert d.FIX_F32Round(float("1.7320508075688772")) == ctypes.c_float(1.7320508075688772).value
    assert d.FIX_F32Bits(1.5) == 0x3FC00000
    assert d.FIX_F32FromBits(0x3FC00000) == 1.5
    print("DLL_FIXES_OK")


if __name__ == "__main__":
    main()
