#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""检查窗口程序和控制台程序的 PE 子系统标记。"""
from __future__ import annotations

import os
import struct
import subprocess
import sys

ROOT = os.path.dirname(os.path.abspath(__file__))
TMP = os.path.join(ROOT, "_T2", "subsystem")
CC = os.path.join(ROOT, "AT-V2.exe")
OBJ = os.path.join(ROOT, "atl_aui3.obj")
GUI, CUI = 2, 3

AUI3_SRC = r'''引用.文件("../../标准库/AUI3/入口.at");
图形.无头(真);
图形.层(1);
图形.创建(32x24){};
'''
HELLO_SRC = '打印("hi");\n'


def subsystem(path: str) -> int:
    with open(path, "rb") as f:
        data = f.read(1024)
    e_lfanew = struct.unpack_from("<I", data, 0x3C)[0]
    return struct.unpack_from("<H", data, e_lfanew + 0x5C)[0]


def compile_case(name: str, src_text: str, flags: list[str], with_obj: bool) -> str:
    src = os.path.join(TMP, name + ".at")
    exe = os.path.join(TMP, name + ".exe")
    with open(src, "w", encoding="utf-8", newline="\n") as f:
        f.write(src_text)
    if os.path.exists(exe):
        os.remove(exe)
    argv = [CC] + flags + ["-exe", os.path.relpath(src, ROOT)]
    if with_obj:
        argv.append(os.path.relpath(OBJ, ROOT))
    cp = subprocess.run(argv, cwd=ROOT, capture_output=True, text=True,
                        encoding="utf-8", errors="replace", timeout=180)
    if cp.returncode != 0 or not os.path.exists(exe):
        raise RuntimeError(f"{name} 编译失败\n{(cp.stdout or '')[-800:]}\n{(cp.stderr or '')[-800:]}")
    return exe


def main() -> int:
    os.makedirs(TMP, exist_ok=True)
    checks = []
    try:
        checks.append(("AUI3 默认 GUI", subsystem(compile_case(
            "aui3_default", AUI3_SRC, [], True)), GUI))
        checks.append(("AUI3 -cui", subsystem(compile_case(
            "aui3_cui", AUI3_SRC, ["-cui"], True)), CUI))
        checks.append(("普通程序默认 CUI", subsystem(compile_case(
            "hello_default", HELLO_SRC, [], False)), CUI))
        checks.append(("普通程序 -gui", subsystem(compile_case(
            "hello_gui", HELLO_SRC, ["-gui"], False)), GUI))
    except Exception as e:
        print(e)
        return 1
    ok = True
    for name, got, want in checks:
        good = got == want
        ok = ok and good
        print(f"{'OK' if good else 'FAIL'} {name}: got={got} want={want}")
    print("AUI3_PE_SUBSYSTEM", "OK" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
