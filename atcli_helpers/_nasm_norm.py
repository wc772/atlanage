#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""nasm 汇编 + COFF 时间戳归一化（合并成一步，便于作为单个构建节点）

用法: _nasm_norm.py <源.asm> <目标.obj>
"""
import os
import subprocess
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from _coff_normalize import normalize   # noqa: E402


def main(argv):
    if len(argv) != 2:
        sys.stderr.write("用法: _nasm_norm.py <源.asm> <目标.obj>\n")
        return 2
    src, dst = argv
    r = subprocess.run(["nasm", "-f", "win64", src, "-o", dst],
                       capture_output=True, timeout=1800)
    if r.returncode != 0:
        sys.stderr.write((r.stderr or b"").decode("utf-8", "replace")[-800:])
        return r.returncode
    if not os.path.exists(dst):
        sys.stderr.write("nasm 未产出 %s\n" % dst)
        return 1
    changed, old = normalize(dst)
    if changed:
        print("COFF 时间戳归一化 0x%08X → 0: %s" % (old, dst))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
