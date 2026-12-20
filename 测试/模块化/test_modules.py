#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""模块化编译、atmeta 导入桩与 -stream 汇编出口验收。"""
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CC = Path(os.environ.get("ATL_CC", str(ROOT / "AT-V2.exe")))
SRC = ROOT / "测试" / "模块化"
OUT = ROOT / "temp" / "modules"
MODBUILD = SRC


def run(cmd, timeout=120):
    r = subprocess.run([str(x) for x in cmd], cwd=ROOT,
                       capture_output=True, timeout=timeout)
    if r.returncode != 0:
        sys.stderr.write((r.stderr or b"").decode("utf-8", "replace")[-4000:])
        raise SystemExit("命令失败 rc=%d: %s" % (r.returncode, " ".join(map(str, cmd))))
    return r


def compile_module(src, obj):
    run([CC, "-c", str(src), "-out=" + str(obj)])
    meta = Path(str(obj) + ".atmeta")
    if not obj.exists() or not meta.exists():
        raise SystemExit("模块产物或 atmeta 缺失: %s" % obj)


def link_and_check(app_obj, lib_obj, exe, expected):
    run([CC, "-link", str(app_obj), str(lib_obj), "-out=" + str(exe)])
    r = subprocess.run([str(exe)], cwd=ROOT, capture_output=True, timeout=30)
    out = (r.stdout or b"").decode("utf-8", "replace")
    if r.returncode != 0 or expected not in out:
        sys.stderr.write(out)
        sys.stderr.write((r.stderr or b"").decode("utf-8", "replace"))
        raise SystemExit("模块运行断言失败，期望 %r" % expected)


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    lib = MODBUILD / "libascii.obj"
    app = MODBUILD / "appascii.obj"
    exe = OUT / "appascii.exe"
    compile_module(SRC / "libascii.at", lib)
    compile_module(SRC / "appascii.at", app)
    link_and_check(app, lib, exe, "ASCII_RESULT=42")

    cnlib = MODBUILD / "cnlib.obj"
    cnapp = MODBUILD / "cnapp.obj"
    cnexe = OUT / "cnapp.exe"
    compile_module(SRC / "cnlib.at", cnlib)
    compile_module(SRC / "cnapp.at", cnapp)
    link_and_check(cnapp, cnlib, cnexe, "CN_RESULT=42")

    hello = OUT / "streamhello.exe"
    run([CC, "-stream", "-exe", str(SRC / "streamhello.at"),
         "-out=" + str(hello)])
    r = subprocess.run([str(hello)], cwd=ROOT, capture_output=True, timeout=30)
    if r.returncode != 0 or b"STREAM_OK" not in (r.stdout or b""):
        raise SystemExit("流式 EXE 运行失败")

    sobj = MODBUILD / "streamlib.obj"
    run([CC, "-stream", "-c", str(SRC / "cnlib.at"), "-out=" + str(sobj)])
    if not sobj.exists() or not Path(str(sobj) + ".atmeta").exists():
        raise SystemExit("流式模块产物缺失")

    for p in [lib, app, cnlib, cnapp, sobj,
              Path(str(lib) + ".atmeta"), Path(str(app) + ".atmeta"),
              Path(str(cnlib) + ".atmeta"), Path(str(cnapp) + ".atmeta"),
              Path(str(sobj) + ".atmeta")]:
        try:
            p.unlink()
        except FileNotFoundError:
            pass

    print("MODULES_STREAM_OK")


if __name__ == "__main__":
    main()
