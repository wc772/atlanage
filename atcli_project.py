#!/usr/bin/env python3

import os
import subprocess

import atcli_discover
from atcli_trim import run_trimmed
from atcli_engine import Ctx, Node

MIN_CC_EXE = 2_500_000
MIN_CC_OBJ = 3_000_000
MIN_CC_ASM = 8_000_000
MIN_RT_ASM = 1_500_000
MIN_RT_OBJ = 3_000_000

SEED = os.environ.get("ATL_SEED", "AT-V2.exe")

TMP = ".atcache/tmp"

CC_ENTRY = "编译器/atlv1.at"

def cc_inputs():

    disc = atcli_discover.discover(CC_ENTRY)
    return [SEED] + disc["inputs"]

def verify_exe_runs(ctx, exe, expect="ok", timeout=300):

    os.makedirs(ctx.p(TMP), exist_ok=True)
    src = os.path.join(TMP, "smoke.at")
    out = os.path.join(TMP, "smoke.exe")
    with open(src, "w", encoding="utf-8", newline="") as f:
        f.write('打印("%s");\n' % expect)
    if os.path.exists(out):
        os.remove(out)
    rc, so, se = ctx.run([ctx.p(exe), "-exe", src, "-out=" + out],
                         timeout=timeout, capture=True)
    if not os.path.exists(out):
        return False, "无法编译小程序 rc=%d %s" % (rc, (se or b"")[-200:].decode("utf-8", "replace"))
    rc2, so2, _ = ctx.run([out], timeout=120, capture=True)
    got = (so2 or b"").decode("utf-8", "replace").strip()
    if got != expect:
        return False, "小程序输出 %r != %r (rc=%d)" % (got, expect, rc2)
    return True, "OK"

def _verify_rt_features(ctx):

    os.makedirs(ctx.p(TMP), exist_ok=True)
    d = ctx.p(TMP)
    with open(os.path.join(d, "data.txt"), "wb") as f:
        f.write("HelloFile".encode("utf-8"))
    cases = [
        ("A1 文件大小",
         '设 n = 文件大小("data.txt");\n如果(n != 9){ 错误打印("期望9 得到" + n); 返回值 3; };\n'),
        ("A3 写入读回",
         '设 h = 文件.创建("o.txt");\n文件.写入(h, "WROTE");\n文件.关闭(h);\n'
         '如果(文件大小("o.txt") != 5){ 错误打印("写后大小错"); 返回值 3; };\n'
         '如果(文件.读取("o.txt") != "WROTE"){ 错误打印("读回错"); 返回值 3; };\n'),
        ("C 溢出报错",
         '设 f = 1;\n设 i = 1;\n循环(i <= 22){ f = f * i; i = i + 1; };\n'

         '错误打印("溢出未报错");\n'),
        ("D1 排序",

         '设 L = [5, 3, 9, 1];\nL.排序();\n'
         '设 r = L.获取(0) * 1000 + L.获取(1) * 100 + L.获取(2) * 10 + L.获取(3);\n'
         '如果(r != 1359){ 错误打印("排序错 " + r); 返回值 3; };\n'),
    ]
    bad = []
    for tag, src in cases:
        p = os.path.join(d, "rt_%s.at" % tag.split()[0])
        e = p[:-3] + ".exe"
        with open(p, "w", encoding="utf-8", newline="") as f:
            f.write(src)
        if os.path.exists(e):
            os.remove(e)
        rc, so, se = ctx.run([ctx.p("AT-V2.exe"), "-exe", p, "-out=" + e],
                             timeout=300, capture=True)
        if not os.path.exists(e):
            bad.append("%s 编译失败" % tag)
            continue
        rc2, so2, se2 = ctx.run([e], cwd=d, timeout=180, capture=True)
        if tag.startswith("C "):
            if rc2 != 70:
                bad.append("%s 期望 exit=70 得到 %d" % (tag, rc2))
        elif rc2 != 0:
            bad.append("%s exit=%d" % (tag, rc2))
    return (not bad), ("; ".join(bad) if bad else "4 项运行时行为全部正确")

def _verify_bootstrap_fixpoint(ctx):

    os.makedirs(ctx.p(TMP), exist_ok=True)
    flags = os.environ.get("ATL_CC_FLAGS", "").split()
    cc_src = ctx.p("编译器", "atlv1.at")

    def compile_with(exe, dst):
        with open(dst, "wb") as fo:
            r = run_trimmed([exe] + flags + [cc_src], stdout=fo,
                            cwd=ctx.p("."), timeout=1800)
        return (r.returncode == 0 and os.path.exists(dst)
                and os.path.getsize(dst) >= MIN_CC_ASM)

    gen1 = ctx.p(TMP, "fp_g1.asm")
    if not compile_with(ctx.p("AT-V2.exe"), gen1):
        return False, "自举编译失败（第 1 代）"

    ref = ctx.p(TMP, "cc.asm")
    if os.path.exists(ref) and os.path.getsize(ref) >= MIN_CC_ASM:
        if open(ref, "rb").read() == open(gen1, "rb").read():
            return True, "不动点：新一代产物 == 种子代产物（1 代编译）"

    obj1 = ctx.p(TMP, "fp_g1.obj")
    exe2 = ctx.p(TMP, "fp_g2.exe")
    rc, _o, err = ctx.run([ctx.p("AT-V2.exe"), "-obj", gen1, "-out=" + obj1],
                          capture=True)
    if rc != 0 or not os.path.exists(obj1):
        return False, "升级档 -obj 失败 rc=%d %s" % (
            rc, (err or b"")[-160:].decode("utf-8", "replace"))
    rc, _o, err = ctx.run([ctx.p("AT-V2.exe"), "-link", obj1, "-out=" + exe2],
                          capture=True)
    if rc != 0 or not os.path.exists(exe2):
        return False, "升级档 -link 失败 rc=%d %s" % (
            rc, (err or b"")[-160:].decode("utf-8", "replace"))
    gen2 = ctx.p(TMP, "fp_g2.asm")
    if not compile_with(exe2, gen2):
        return False, "自举编译失败（第 2 代）"
    if open(gen1, "rb").read() == open(gen2, "rb").read():
        return True, "相邻两代汇编逐字节相同（升级档：+1 代收敛）"
    return False, "相邻两代汇编不同 → 未收敛"

def _step(which):

    return ["python", os.path.join("构建辅助", "构建步骤.py"), which]

def make_graph():
    N = []

    N.append(Node(
        name="rt.asm",
        desc="运行时汇编（AT-V2.exe 编译 atl_rt.at）",
        inputs=["编译器/atl_rt.at", SEED, "atcli_trim.py"],
        outputs=["_atl_build.asm"],
        size_min=MIN_RT_ASM,
        sandbox=True,
        cmd=lambda c: _step("rt.asm"),
    ))

    N.append(Node(
        name="rt.norm",
        desc="规范化汇编（剥离运行时外壳与重复符号）",
        deps=["rt.asm"],
        inputs=["_atl_build.asm", "atcli_trim.py", "构建辅助/构建步骤.py"],
        outputs=[os.path.join(TMP, "rt.asm")],
        size_min=MIN_RT_ASM,
        sandbox=True,
        cmd=lambda c: _step("rt.norm"),
    ))

    N.append(Node(
        name="rt.obj",
        desc="汇编 → atl_rt.obj (AT 自研汇编器 -obj；零 C 依赖)",
        deps=["rt.norm"],
        inputs=[SEED, os.path.join(TMP, "rt.asm")],
        outputs=["atl_rt.obj"],
        size_min=MIN_RT_OBJ,
        sandbox=True,
        cmd=lambda c: [SEED, "-obj", os.path.join(TMP, "rt.asm"),
                       "-out=atl_rt.obj"],
    ))

    N.append(Node(
        name="cc.asm",
        desc="自举汇编 (种子编译器 编译器/atlv1.at；输入自动发现)",
        deps=[],
        inputs=cc_inputs(),
        outputs=[os.path.join(TMP, "cc.asm")],
        size_min=MIN_CC_ASM,
        cmd=lambda c: _step("cc.asm"),
    ))

    N.append(Node(
        name="cc.obj",
        desc="汇编 → 编译器 obj (种子编译器 -obj x.asm；隐式输入 atl_rt.obj 已声明)",
        deps=["cc.asm"],
        inputs=["atl_rt.obj", os.path.join(TMP, "cc.asm")],
        outputs=[os.path.join(TMP, "cc.obj")],
        size_min=MIN_CC_OBJ,
        sandbox=True,
        cmd=lambda c: [SEED, "-obj", os.path.join(TMP, "cc.asm"),
                       "-out=" + os.path.join(TMP, "cc.obj")],
    ))

    N.append(Node(
        name="cc.link",
        desc="链接候选编译器 (种子编译器 -link cc.obj；同需 atl_rt.obj)",
        deps=["cc.obj"],
        inputs=[SEED, "atl_rt.obj", os.path.join(TMP, "cc.obj")],
        outputs=[os.path.join(TMP, "AT-V2_cand.exe")],
        size_min=MIN_CC_EXE,
        sandbox=True,
        cmd=lambda c: [SEED, "-link", os.path.join(TMP, "cc.obj"),
                       "-out=" + os.path.join(TMP, "AT-V2_cand.exe")],
    ))

    N.append(Node(
        name="cc.verify",
        desc="候选编译器可用性校验（真编译+真运行；不缓存）",
        deps=["cc.link"],
        outputs=[os.path.join(TMP, "AT-V2_cand.exe")],
        size_min=MIN_CC_EXE,
        verify=lambda c: verify_exe_runs(c, os.path.join(TMP, "AT-V2_cand.exe")),
        side_effect=True,
        cmd=None,
    ))

    N.append(Node(
        name="AT-V2.exe",
        desc="安装新编译器（校验通过才替换，旧版备份为 AT-V2_good.exe）",
        deps=["cc.verify"],
        inputs=[],
        outputs=["AT-V2.exe"],
        size_min=MIN_CC_EXE,
        always=True,
        cmd=lambda c: _step("install"),
    ))

    N.append(Node(
        name="rt.verify",
        desc="运行时行为校验（文件大小/写入读回/溢出报错/排序）",
        deps=["rt.obj", "AT-V2.exe"],
        side_effect=True,
        verify=_verify_rt_features,
        cmd=None,
    ))

    N.append(Node(
        name="cc.converge",
        desc="自举不动点校验（新代产物 == 种子代 cc.asm；不等则升级一整代再比）",
        deps=["AT-V2.exe"],
        inputs=[os.path.join(TMP, "cc.asm")],
        side_effect=True,
        verify=_verify_bootstrap_fixpoint,
        cmd=None,
    ))

    N.append(Node(
        name="tests",
        desc="测试/ 原生门禁",
        deps=["AT-V2.exe", "rt.obj"],
        side_effect=True,
        cmd=lambda c: ["python", "run_tests_native.py"],
    ))

    N.append(Node(
        name="check",
        desc="完整验收（构建 + 不动点校验 + 测试 + 运行时行为）",
        deps=["tests", "rt.verify", "cc.converge"],
        cmd=None,
    ))

    N.append(Node(
        name="gate",
        desc="迭代门禁：AT-V2.exe + rt.verify + 原生测试（不含收敛）",
        deps=["AT-V2.exe", "rt.verify", "tests"],
        cmd=None,
    ))

    N.append(Node(
        name="syntax",
        desc="前端自检 AT-V2.exe -check 编译器/atlv1.at",
        inputs=cc_inputs(),
        side_effect=True,
        cmd=lambda c: [SEED, "-check", CC_ENTRY],
    ))

    N.append(Node(
        name="dev",
        desc="dev 快车道：编译 + 原生测试",
        deps=["AT-V2.exe", "tests"],
        cmd=None,
    ))

    return N

DEFAULT_TARGET = "AT-V2.exe"
ALL_TARGET = "check"
TEST_TARGETS = ["tests"]
