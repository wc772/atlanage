#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""直出、导出表、重定位、AT/ctypes 动态加载、手动转发。"""
import ctypes
import os
import struct
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CC = Path(os.environ.get("ATL_CC", str(ROOT / "AT-V2.exe")))
OUT = ROOT / "temp" / "dll_phase1"
SRC = ROOT / "测试" / "dll"


def run(argv, **kw):
    return subprocess.run([str(x) for x in argv], cwd=ROOT, capture_output=True, **kw)


def compile_at(mode, src, out):
    r = run([CC, mode, src, "-out=" + str(out)], timeout=300)
    if r.returncode != 0 or not out.exists():
        sys.stderr.write((r.stderr or b"").decode("utf-8", "replace")[-2000:])
        raise SystemExit("编译失败: %s %s" % (mode, src))


def check_pe(path):
    b = path.read_bytes()
    chars = struct.unpack_from("<H", b, 0x96)[0]
    dllchars = struct.unpack_from("<H", b, 0xDE)[0]
    exp_rva, exp_size = struct.unpack_from("<II", b, 0x108)
    rel_rva, rel_size = struct.unpack_from("<II", b, 0x108 + 5 * 8)
    assert chars & 0x2000, "DLL 标志缺失: 0x%04X" % chars
    assert dllchars & 0x0040, "DYNAMIC_BASE 缺失: 0x%04X" % dllchars
    assert exp_rva and exp_size, "导出目录为空"
    assert rel_rva and rel_size, "重定位目录为空"
    return chars, dllchars, exp_rva, exp_size, rel_rva, rel_size


def main():
    if not CC.exists():
        raise SystemExit("找不到编译器: %s" % CC)
    OUT.mkdir(parents=True, exist_ok=True)

    basic = OUT / "atbasic.dll"
    fwd = OUT / "atfwd.dll"
    host = OUT / "atdll_host.exe"
    strcall = OUT / "atstr.exe"

    compile_at("-dll", SRC / "基础.at", basic)
    compile_at("-dll", SRC / "转发.at", fwd)
    compile_at("-exe", SRC / "宿主.at", host)
    compile_at("-exe", SRC / "字符串调用.at", strcall)

    info = check_pe(basic)
    print("PE  basic chars=0x%04X dllchars=0x%04X exp=%X/%d rel=%X/%d" % info)
    check_pe(fwd)

    d0 = ctypes.WinDLL(str(basic))
    d0.ATAdd.argtypes = [ctypes.c_int64, ctypes.c_int64]
    d0.ATAdd.restype = ctypes.c_int64
    d0.ATMul.argtypes = [ctypes.c_int64, ctypes.c_int64]
    d0.ATMul.restype = ctypes.c_int64
    assert d0.ATAdd(2, 3) == 5
    assert d0.ATMul(6, 7) == 42
    print("ctypes direct OK")

    # 转发目标按 basename 解析，先加载原 DLL 让加载器能命中。
    d1 = ctypes.WinDLL(str(fwd))
    d1.ATAddFwd.argtypes = [ctypes.c_int64, ctypes.c_int64]
    d1.ATAddFwd.restype = ctypes.c_int64
    assert d1.ATAddFwd(10, 20) == 30
    print("ctypes forward OK")

    r = run([host], timeout=60)
    text = (r.stdout or b"").decode("utf-8", "replace")
    if r.returncode != 0 or "ATAdd(2,3)=5" not in text:
        sys.stderr.write(text)
        sys.stderr.write((r.stderr or b"").decode("utf-8", "replace"))
        raise SystemExit("AT 宿主加载/重定位失败")
    print("AT host load/rebase OK")

    r = run([strcall], timeout=60)
    text = (r.stdout or b"").decode("utf-8", "replace")
    if r.returncode != 0 or "lstrlenA(hello)=5" not in text:
        sys.stderr.write(text)
        raise SystemExit("系统.调用 字符串参数失败")
    print("string FFI OK")

    print("PHASE1_DLL_OK")


if __name__ == "__main__":
    main()
