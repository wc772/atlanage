#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""C结构 声明 / 布局 / 创建 / 字段访问 / 跨语言指针互操作。"""
import ctypes
import os
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CC = Path(os.environ.get("ATL_CC", str(ROOT / "AT-V2.exe")))
OUT = ROOT / "temp" / "dll_phase2b"
SRC = ROOT / "测试" / "dll"


def run(argv, **kw):
    return subprocess.run([str(x) for x in argv], cwd=ROOT, capture_output=True, **kw)


def compile_at(mode, src, out):
    r = run([CC, mode, str(src), "-out=" + str(out)], timeout=300)
    if r.returncode != 0 or not out.exists():
        sys.stderr.write((r.stderr or b"").decode("utf-8", "replace")[-3000:])
        raise SystemExit("编译失败: %s %s" % (mode, src))


class Vec(ctypes.Structure):
    _fields_ = [("x", ctypes.c_float), ("y", ctypes.c_float), ("z", ctypes.c_float)]


class Rec(ctypes.Structure):
    _fields_ = [
        ("id", ctypes.c_int64),
        ("tag", ctypes.c_uint8),
        ("value", ctypes.c_double),
        ("count", ctypes.c_int32),
    ]


class Point(ctypes.Structure):
    _fields_ = [("x", ctypes.c_int32), ("y", ctypes.c_int32)]


class TwoInts(ctypes.Structure):
    _fields_ = [("a", ctypes.c_int64), ("b", ctypes.c_int64)]


class TwoDoubles(ctypes.Structure):
    _fields_ = [("x", ctypes.c_double), ("y", ctypes.c_double)]


class ThreeInts(ctypes.Structure):
    _fields_ = [("a", ctypes.c_int64), ("b", ctypes.c_int64), ("c", ctypes.c_int64)]


class Mixed(ctypes.Structure):
    _fields_ = [("id", ctypes.c_int64), ("x", ctypes.c_float), ("y", ctypes.c_float)]


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    exe = OUT / "cstruct.exe"
    dll = OUT / "atcstruct.dll"
    compile_at("-exe", SRC / "C结构.at", exe)
    r = run([exe], timeout=120)
    text = (r.stdout or b"").decode("utf-8", "replace")
    if r.returncode != 0 or "CSTRUCT_OK" not in text or "CSTRUCT_RC=0" not in text:
        sys.stderr.write(text)
        sys.stderr.write((r.stderr or b"").decode("utf-8", "replace"))
        raise SystemExit("C结构 语言层验收失败")
    print("C结构 布局/字段/创建 OK（含 GetSystemTime 真 C 调用）")

    byval = OUT / "byval.exe"
    compile_at("-exe", SRC / "按值结构.at", byval)
    r = run([byval], timeout=120)
    btext = (r.stdout or b"").decode("utf-8", "replace")
    if r.returncode != 0 or "STRUCT_BYVALUE_OK" not in btext or "STRUCT_BYVALUE_RC=0" not in btext:
        sys.stderr.write(btext)
        sys.stderr.write((r.stderr or b"").decode("utf-8", "replace"))
        raise SystemExit("C结构 按值 ABI 验收失败")
    print("C结构 按值 ABI OK（PtInRect 传参 / 8B·16B INTEGER·SSE 返回 / 隐藏返回指针）")

    compile_at("-dll", SRC / "结构导出.at", dll)
    d = ctypes.WinDLL(str(dll))
    d.ATVecSum.argtypes = [ctypes.POINTER(Vec)]
    d.ATVecSum.restype = ctypes.c_float
    v = Vec(1.5, 2.0, 3.25)
    got = d.ATVecSum(ctypes.byref(v))
    if abs(got - 6.75) > 1e-6:
        raise SystemExit("结构体指针传参失败: %r" % got)
    print("ctypes 结构体指针传参 OK")

    d.ATVecMake.argtypes = [ctypes.c_float] * 3
    d.ATVecMake.restype = ctypes.c_void_p
    p = d.ATVecMake(4.5, 5.5, 6.5)
    if not p:
        raise SystemExit("结构体指针返回为空")
    got = Vec.from_address(p)
    if (got.x, got.y, got.z) != (4.5, 5.5, 6.5):
        raise SystemExit("结构体布局/返回值不符: %r" % ((got.x, got.y, got.z),))
    print("ctypes 读取 AT 结构体内存 OK（向量 12 字节）")

    d.ATRecFill.argtypes = [ctypes.POINTER(Rec), ctypes.c_int64, ctypes.c_uint8,
                            ctypes.c_double, ctypes.c_int32]
    d.ATRecFill.restype = ctypes.c_int32
    d.ATRecCheck.argtypes = [ctypes.POINTER(Rec)]
    d.ATRecCheck.restype = ctypes.c_double
    r1 = Rec()
    if d.ATRecFill(ctypes.byref(r1), 1234567890123, 7, 2.5, 42) != 1:
        raise SystemExit("AT 写入 ctypes 结构体失败")
    if r1.id != 1234567890123 or r1.value != 2.5 or r1.count != 42:
        raise SystemExit("混合字段布局不符: %r" % ((r1.id, r1.tag, r1.value, r1.count),))
    if d.ATRecCheck(ctypes.byref(r1)) != 2.5:
        raise SystemExit("AT 读回 ctypes 结构体失败")
    print("ctypes 混合字段(i64/u8/f64/i32)双向 OK")

    # 导出侧 C结构 按值（8B/16B INTEGER/SSE、>16B 隐藏返回指针）
    byval_dll = OUT / "atstructbyval.dll"
    compile_at("-dll", SRC / "结构按值导出.at", byval_dll)
    b = ctypes.WinDLL(str(byval_dll))
    b.ATPointSum.argtypes = [Point]
    b.ATPointSum.restype = ctypes.c_int32
    if b.ATPointSum(Point(7, 9)) != 16:
        raise SystemExit("导出侧 8B 结构按值传参失败")
    b.ATMakePoint.argtypes = [ctypes.c_int32, ctypes.c_int32]
    b.ATMakePoint.restype = Point
    got_point = b.ATMakePoint(4, 6)
    if (got_point.x, got_point.y) != (4, 6):
        raise SystemExit("导出侧 8B 结构按值返回失败: %r" % ((got_point.x, got_point.y),))
    b.ATTwoIntsDiff.argtypes = [TwoInts]
    b.ATTwoIntsDiff.restype = ctypes.c_int64
    if b.ATTwoIntsDiff(TwoInts(20, 5)) != 15:
        raise SystemExit("导出侧 16B INTEGER 结构按值传参失败")
    b.ATMakeTwoInts.argtypes = [ctypes.c_int64, ctypes.c_int64]
    b.ATMakeTwoInts.restype = TwoInts
    got_two = b.ATMakeTwoInts(11, 22)
    if (got_two.a, got_two.b) != (11, 22):
        raise SystemExit("导出侧 16B INTEGER 结构按值返回失败")
    b.ATTwoDoublesSum.argtypes = [TwoDoubles]
    b.ATTwoDoublesSum.restype = ctypes.c_double
    if abs(b.ATTwoDoublesSum(TwoDoubles(1.25, 2.5)) - 3.75) > 1e-9:
        raise SystemExit("导出侧 16B SSE 结构按值传参失败")
    b.ATMakeTwoDoubles.argtypes = [ctypes.c_double, ctypes.c_double]
    b.ATMakeTwoDoubles.restype = TwoDoubles
    got_d = b.ATMakeTwoDoubles(3.5, 4.25)
    if abs(got_d.x - 3.5) > 1e-9 or abs(got_d.y - 4.25) > 1e-9:
        raise SystemExit("导出侧 16B SSE 结构按值返回失败")
    b.ATThreeIntsSum.argtypes = [ThreeInts]
    b.ATThreeIntsSum.restype = ctypes.c_int64
    if b.ATThreeIntsSum(ThreeInts(1, 2, 3)) != 6:
        raise SystemExit("导出侧 >16B 结构按值传参失败")
    b.ATMakeThreeInts.argtypes = [ctypes.c_int64] * 3
    b.ATMakeThreeInts.restype = ThreeInts
    got_three = b.ATMakeThreeInts(5, 6, 7)
    if (got_three.a, got_three.b, got_three.c) != (5, 6, 7):
        raise SystemExit("导出侧 >16B 结构隐藏返回指针失败")
    b.ATMixedScore.argtypes = [Mixed]
    b.ATMixedScore.restype = ctypes.c_double
    if abs(b.ATMixedScore(Mixed(10, 1.5, 2.25)) - 13.75) > 1e-6:
        raise SystemExit("导出侧 混合分类结构按值传参失败")
    b.ATMakeMixed.argtypes = [ctypes.c_int64, ctypes.c_float, ctypes.c_float]
    b.ATMakeMixed.restype = Mixed
    got_m = b.ATMakeMixed(8, 1.25, 2.5)
    if got_m.id != 8 or abs(got_m.x - 1.25) > 1e-6 or abs(got_m.y - 2.5) > 1e-6:
        raise SystemExit("导出侧 混合分类结构返回失败")
    print("导出侧 C结构 按值 ABI（8B/16B INTEGER/SSE、混合、>16B 隐藏返回）OK")

    # 导出侧变参表（... 后跟尾部类型）
    var_dll = OUT / "atvararg.dll"
    compile_at("-dll", SRC / "变参导出.at", var_dll)
    v = ctypes.WinDLL(str(var_dll))
    v.ATVarSum3.argtypes = [ctypes.c_int64] * 4
    v.ATVarSum3.restype = ctypes.c_int64
    if v.ATVarSum3(1, 2, 3, 4) != 10:
        raise SystemExit("导出侧变参 i64 寄存器参数失败")
    v.ATVarSum6.argtypes = [ctypes.c_int64] * 6
    v.ATVarSum6.restype = ctypes.c_int64
    if v.ATVarSum6(1, 2, 3, 4, 5, 6) != 21:
        raise SystemExit("导出侧变参 i64 寄存器+栈参数失败")
    v.ATVarDouble3.argtypes = [ctypes.c_double] * 3
    v.ATVarDouble3.restype = ctypes.c_double
    if abs(v.ATVarDouble3(1.5, 2.25, 3.25) - 7.0) > 1e-9:
        raise SystemExit("导出侧变参 f64 失败")
    v.ATVarFloatInt.argtypes = [ctypes.c_double, ctypes.c_double, ctypes.c_int64]
    v.ATVarFloatInt.restype = ctypes.c_double
    if abs(v.ATVarFloatInt(1.5, 2.5, 4) - 8.0) > 1e-9:
        raise SystemExit("导出侧变参 f64+i64 GPR 占位失败")
    print("导出侧变参表（寄存器/栈/f64 GPR 占位）OK")
    print("PHASE2B_CSTRUCT_OK")


if __name__ == "__main__":
    main()
