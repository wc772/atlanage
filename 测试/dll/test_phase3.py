#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""钩子引擎（IAT/内联/VMT/EAT）+ x64 指令解码语料。"""
import ctypes
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CC = Path(os.environ.get("ATL_CC", str(ROOT / "AT-V2.exe")))
OUT = ROOT / "temp" / "dll_phase3"
SRC = ROOT / "测试" / "dll"


def run(argv, **kw):
    return subprocess.run([str(x) for x in argv], cwd=ROOT, capture_output=True, **kw)


def compile_at(mode, src, out):
    r = run([CC, mode, str(src), "-out=" + str(out)], timeout=300)
    if r.returncode != 0 or not out.exists():
        sys.stderr.write((r.stderr or b"").decode("utf-8", "replace")[-3000:])
        raise SystemExit("编译失败: %s %s" % (mode, src))


# 固定指令语料：(字节, 期望长度)。长度 0 表示"解码器安全拒绝"。
CORPUS = [
    ("90", 1),
    ("cc", 1),
    ("c3", 1),
    ("55", 1),
    ("50", 1),
    ("4889e5", 3),
    ("48895c2408", 5),
    ("4883ec28", 4),
    ("4881ec88000000", 7),
    ("48 83 64 24 20 00", 6),
    ("b807000000", 5),
    ("48b88877665544332211", 10),
    ("e9 01000000", 5),
    ("eb 05", 2),
    ("0f84 01000000", 6),
    ("7405", 2),
    ("ff25 00000000", 6),
    ("ff15 00000000", 6),
    ("8b05 00000000", 6),
    ("488b0d 00000000", 7),
    ("8b 04 25 00000000", 7),
    ("48 8b 44 24 10", 5),
    ("66 0f 1f 44 00 00", 6),
    ("0f 1f 80 00000000", 7),
    ("f3 0f 10 05 00000000", 8),
    ("66 48 0f 28 c1", 5),
    ("f3 0f 1e fa", 4),
    ("c5 f8 10 05 00000000", 8),
    ("c5 f9 6f 04 24", 5),
    ("c4 e2 79 18 00", 5),
    ("c4 e3 79 0c c1 01", 6),
    ("a0 8877665544332211", 9),
    ("a1 8877665544332211", 9),
    ("67 a0 88776655", 6),
    ("e8 00000000", 5),
    ("48 f7 d0", 3),
    ("49 f7 c0 01000000", 7),
    ("f6 c1 01", 3),
    ("f6 d1", 2),
    ("0f 05", 2),
    ("0f 0b", 2),
    ("0f af c1", 3),
    ("48 8d 05 00000000", 7),
    ("4c 8b dc", 3),
    ("c7 44 24 30 00000000", 8),
    ("48 c7 c0 ffffffff", 7),
    ("0f b6 c0", 3),
    ("0f b7 04 24", 4),
    ("c6 00 01", 3),
    ("40 53", 2),
    ("41 57", 2),
    ("48 89 5c 24 08", 5),
    ("4c 89 5c 24 08", 5),
    # EVEX / XOP：安全拒绝
    ("62 f1 7c 48 58 c1", 6),
    ("8f e9 78 90 c1", 5),
    ("8f e8 78 01 c1", 0),
]

# 相对位移/ RIP 偏移断言：(字节, rel偏移或-1, rip偏移或-1)
REL_CORPUS = [
    ("e8 01000000", 1, -1),
    ("0f84 01000000", 2, -1),
    ("7405", 1, -1),
    ("ff25 00000000", -1, 2),
    ("8b05 00000000", -1, 2),
    ("f3 0f 10 05 00000000", -1, 4),
    ("c5 f8 10 05 00000000", -1, 4),
    ("62 f1 7c 08 58 05 00000000", -1, 6),
    ("8f e9 78 90 05 00000000", -1, 5),
]


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    exe = OUT / "hookbase.exe"
    compile_at("-exe", SRC / "钩子基础.at", exe)
    r = run([exe], timeout=120)
    text = (r.stdout or b"").decode("utf-8", "replace")
    if r.returncode != 0 or "HOOK_ALL_OK" not in text:
        sys.stderr.write(text)
        sys.stderr.write((r.stderr or b"").decode("utf-8", "replace"))
        raise SystemExit("钩子功能验收失败")
    print(text.strip())

    stress = OUT / "hookstress.exe"
    compile_at("-exe", SRC / "钩子压测.at", stress)
    r = run([stress], timeout=180)
    stext = (r.stdout or b"").decode("utf-8", "replace")
    if r.returncode != 0 or "HOOK_STRESS_OK" not in stext or "HOOK_STRESS_RC=0" not in stext:
        sys.stderr.write(stext)
        sys.stderr.write((r.stderr or b"").decode("utf-8", "replace"))
        raise SystemExit("钩子多线程压测失败")
    print("钩子多线程压测 OK（2 线程 × 3000 次穿越 relay/trampoline）")

    dll = OUT / "atdecode.dll"
    compile_at("-dll", SRC / "解码导出.at", dll)
    d = ctypes.WinDLL(str(dll))
    d.ATDecodeLen.argtypes = [ctypes.c_void_p]
    d.ATDecodeLen.restype = ctypes.c_int32
    d.ATDecodeRel.argtypes = [ctypes.c_void_p]
    d.ATDecodeRel.restype = ctypes.c_int32
    d.ATDecodeRip.argtypes = [ctypes.c_void_p]
    d.ATDecodeRip.restype = ctypes.c_int32

    buf = ctypes.create_string_buffer(64)
    bad = []
    for hexs, want in CORPUS:
        raw = bytes.fromhex(hexs.replace(" ", ""))
        ctypes.memmove(buf, raw + b"\xcc" * (64 - len(raw)), 64)
        got = d.ATDecodeLen(ctypes.cast(buf, ctypes.c_void_p))
        if got != want:
            bad.append("len %-24s want=%d got=%d" % (hexs, want, got))
    for hexs, wrel, wrip in REL_CORPUS:
        raw = bytes.fromhex(hexs.replace(" ", ""))
        ctypes.memmove(buf, raw + b"\xcc" * (64 - len(raw)), 64)
        addr = ctypes.cast(buf, ctypes.c_void_p)
        rel = d.ATDecodeRel(addr)
        rip = d.ATDecodeRip(addr)
        if rel != wrel:
            bad.append("rel %-24s want=%d got=%d" % (hexs, wrel, rel))
        if rip != wrip:
            bad.append("rip %-24s want=%d got=%d" % (hexs, wrip, rip))
    if bad:
        for line in bad:
            sys.stderr.write(line + "\n")
        raise SystemExit("解码语料失败 %d 条" % len(bad))
    print("decode corpus OK (%d 长度 + %d 位移)" % (len(CORPUS), len(REL_CORPUS)))
    print("PHASE3_HOOK_OK")


if __name__ == "__main__":
    main()
