#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""检查生成程序导入的 GDI 函数及数量。"""
import importlib.util
import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.abspath(__file__))
CC = os.path.join(ROOT, "AT-V2.exe")
OBJ = os.path.join(ROOT, "atl_aui3.obj")

PROBE = os.path.join(ROOT, "测试", "AUI3规格", "110_后端信息.at")

STAGES = {"now": 0, "P0": 15, "P1": 9, "P2": 9, "P3": 3, "P4": 0, "P5": 0, "P6": 0}

BUCKETS = {
    "A 字形/文本": ["CreateFontW", "TextOutW", "GetTextExtentPoint32W",
                    "GetTextMetricsW", "SetBkMode", "SetTextColor"],
    "B DIB/DC 生命周期": ["CreateCompatibleDC", "CreateDIBSection", "SelectObject",
                          "DeleteObject", "DeleteDC"],
    "C 呈现": ["StretchDIBits"],
    "D GL 窗口绑定": ["ChoosePixelFormat", "SetPixelFormat", "SwapBuffers"],
}


def load_pe_imports():
    """工具/pe_imports.py 是零依赖模块，按路径载入，避免污染 sys.path。"""
    path = os.path.join(ROOT, "工具", "pe_imports.py")
    spec = importlib.util.spec_from_file_location("pe_imports", path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


def build_probe():
    """用自举编译器编一个 AUI3 用例，返回产物 exe 路径；失败返回 (None, 说明)。"""
    if not os.path.isfile(CC):
        return None, "找不到 %s" % CC
    if not os.path.isfile(OBJ):
        return None, "找不到 %s（先跑 .\\build_aui3.ps1）" % OBJ
    if not os.path.isfile(PROBE):
        return None, "找不到探针用例 %s" % PROBE

    exe = PROBE[:-3] + ".exe"
    if os.path.exists(exe):
        try:
            os.remove(exe)
        except OSError:
            return None, "旧产物删不掉（被占用？）: %s" % exe

    rel_src = os.path.relpath(PROBE, ROOT)
    rel_obj = os.path.relpath(OBJ, ROOT)
    print("[编译] %s -exe %s %s" % (os.path.basename(CC), rel_src, rel_obj))
    cp = subprocess.run([CC, "-exe", rel_src, rel_obj], cwd=ROOT,
                        capture_output=True, text=True,
                        encoding="utf-8", errors="replace", timeout=300)
    if not os.path.exists(exe):
        tail = ((cp.stdout or "") + (cp.stderr or "")).strip().splitlines()[-6:]
        return None, "编译未产出 exe\n" + "\n".join(tail)
    return exe, ""


def main(argv):
    stage = "now"
    expect = None
    exe = None
    breakdown = "--breakdown" in argv

    if "--stage" in argv:
        stage = argv[argv.index("--stage") + 1]
    if "--expect-gdi" in argv:
        expect = int(argv[argv.index("--expect-gdi") + 1])
    if "--exe" in argv:
        exe = argv[argv.index("--exe") + 1]

    if expect is None:
        if stage not in STAGES:
            print("未知 stage: %s（可选 %s）" % (stage, " / ".join(STAGES)))
            return 1
        expect = STAGES[stage]

    if exe:
        if not os.path.isfile(exe):
            print("找不到产物 %s" % exe)
            return 1
        print("[量现成产物] %s" % exe)
    else:
        exe, err = build_probe()
        if exe is None:
            print("❌ 未达标（拿不到产物）：%s" % err)
            print("   期望 gdi32 条数 = %d（stage=%s）" % (expect, stage))
            return 1

    pe_mod = load_pe_imports()
    try:
        pe = pe_mod.load(exe)
        imps = pe.imports()
    except ValueError as e:
        print("❌ 解析失败：%s" % e)
        return 1

    gdi = imps.get("gdi32.dll", [])
    n = len(gdi)

    print()
    print("产物   : %s" % os.path.basename(exe))
    print("架构   : %s" % ("PE32+ / x64" if pe.is64 else "PE32 / x86"))
    print("gdi32  : %d 条（stage=%s 期望 %d）" % (n, stage, expect))
    if breakdown and gdi:
        print()
        for bname, syms in BUCKETS.items():
            hit = [s for s in syms if s in gdi]
            if hit:
                print("  %-18s %d 个：%s" % (bname, len(hit), ", ".join(hit)))
        known = set(sum(BUCKETS.values(), []))
        extra = [s for s in gdi if s not in known]
        if extra:
            print("  %-18s %d 个：%s" % ("未归桶", len(extra), ", ".join(extra)))

    print()
    if n == expect:
        if expect:
            print("✅ 达标：与 stage=%s 的期望一致（还要降到 0 才算真收口）" % stage)
        else:
            print("✅ 达标：产物导入表里已经没有 gdi32")
        return 0

    if n > expect:
        print("❌ 未达标：还多 %d 条 gdi32" % (n - expect))
    else:
        print("❌ 未达标：比期望少 %d 条（门禁阈值过时了，该更新阶梯）" % (expect - n))
    print("   阶梯：now 15 → P1 9 → P2 9 → P3 3 → P4 0 → P5 0 → P6 0")
    return 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
