#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""定义编译器自举、运行时构建和回归测试的目标及依赖。"""
import os
import subprocess

import atcli_discover
from atcli_trim import run_trimmed
from atcli_engine import Ctx, Node

# 尺寸基线
MIN_CC_EXE = 2_500_000      # 完整编译器含运行时 ≈ 2.90 MB
MIN_CC_OBJ = 3_000_000      # 编译器目标文件 ≈ 3.56 MB
MIN_CC_ASM = 8_000_000      # 自举汇编 ≈ 9.1 MB
MIN_RT_ASM = 600_000        # 运行时汇编 ≈ 0.71 MB
MIN_RT_OBJ = 250_000        # 运行时 obj ≈ 0.32 MB

# 种子编译器: 驱动构建链的"已知可用"编译器（外部工具，不参与图内依赖，用于破环）
SEED = os.environ.get("ATL_SEED", "AT-V2.exe")

TMP = ".atcache/tmp"

# 递归解析文件和模块引用，计算编译器输入集。
CC_ENTRY = "self-hosted/atlv1.at"


def cc_inputs():
    """编译器输入 = 自动发现的源码集 + 种子编译器本身"""
    disc = atcli_discover.discover(CC_ENTRY)
    return [SEED] + disc["inputs"]


# 校验器
def verify_exe_runs(ctx, exe, expect="ok", timeout=300):
    """编译并运行示例，检查可执行文件。"""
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
    """校验运行时行为。"""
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
    """自举不动点校验（取代原「同编译器连编两次比确定性」）。"""
    os.makedirs(ctx.p(TMP), exist_ok=True)
    flags = os.environ.get("ATL_CC_FLAGS", "").split()
    cc_src = ctx.p("self-hosted", "atlv1.at")

    def compile_with(exe, dst):
        with open(dst, "wb") as fo:
            r = run_trimmed([exe] + flags + [cc_src], stdout=fo,
                            cwd=ctx.p("."), timeout=1800)
        return (r.returncode == 0 and os.path.exists(dst)
                and os.path.getsize(dst) >= MIN_CC_ASM)

    gen1 = ctx.p(TMP, "fp_g1.asm")
    if not compile_with(ctx.p("AT-V2.exe"), gen1):
        return False, "自举编译失败（第 1 代）"

    ref = ctx.p(TMP, "cc.asm")           # 种子代产物（图内 cc.asm 节点的 artifact）
    if os.path.exists(ref) and os.path.getsize(ref) >= MIN_CC_ASM:
        if open(ref, "rb").read() == open(gen1, "rb").read():
            return True, "不动点：新一代产物 == 种子代产物（1 代编译）"

    # 升级档：再造一代，要求相邻两代逐字节相同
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


# 图定义
def _step(which):
    """调用 atcli_helpers/_atcli_step.py 的一个步骤"""
    return ["python", os.path.join("atcli_helpers", "_atcli_step.py"), which]


def make_graph():
    N = []

    N.append(Node(
        name="rt.asm",
        desc="运行时汇编 (自举编译器 AT-V2.exe 编 atl_rt.at → _atl_build.asm；ATL_RT_ASM=atlc 回退)",
        inputs=["self-hosted/atl_rt.at", "self-hosted/atl_atg_runtime.at",
                "self-hosted/atl_proc_runtime.at", SEED, "atcli_trim.py", "atcli_helpers/seed_source.py"],
        outputs=["_atl_build.asm"],
        size_min=MIN_RT_ASM,
        sandbox=True,
        cmd=lambda c: _step("rt.asm"),
    ))

    N.append(Node(
        name="rt.norm",
        desc="规范化汇编 (_strip_tmp+_rt_fix；无条件执行，治链接期符号抢占)",
        deps=["rt.asm"],
        inputs=["_strip_tmp.py", "_rt_fix.py", "_atl_build.asm", "atcli_trim.py"],
        outputs=[os.path.join(TMP, "rt.asm")],
        size_min=MIN_RT_ASM,
        sandbox=True,
        cmd=lambda c: _step("rt.norm"),
    ))

    # 附注：nasm 的 COFF 时间戳归一化步骤随之不再需要。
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

    # inputs 由 atcli_discover 递归扫 引用.文件 / 引用.模块导入 自动得出。
    N.append(Node(
        name="cc.asm",
        desc="自举汇编 (种子编译器 self-hosted/atlv1.at；输入自动发现)",
        deps=[],
        inputs=cc_inputs() + ["atcli_helpers/seed_source.py"],
        outputs=[os.path.join(TMP, "cc.asm")],
        size_min=MIN_CC_ASM,
        cmd=lambda c: _step("cc.asm"),
    ))

    N.append(Node(
        name="cc.obj",
        desc="汇编 → 编译器 obj (stage-0 种子 + 稳定运行时；不依赖漂移 rt.obj)",
        deps=["cc.asm"],
        inputs=[SEED, "atl_rt_boot.obj", "atcli_trim.py",
                os.path.join(TMP, "cc.asm")],
        outputs=[os.path.join(TMP, "cc.obj")],
        size_min=MIN_CC_OBJ,
        sandbox=False,
        cmd=lambda c: _step("cc.obj"),
    ))

    # 6. 链接出新编译器（产出到候选路径，校验通过才安装）
    N.append(Node(
        name="cc.link",
        desc="链接候选编译器 (stage-0 种子 + atl_rt_boot.obj；隔离目录)",
        deps=["cc.obj"],
        inputs=[SEED, "atl_rt_boot.obj", "atcli_trim.py",
                os.path.join(TMP, "cc.obj")],
        outputs=[os.path.join(TMP, "AT-V2_cand.exe")],
        size_min=MIN_CC_EXE,
        sandbox=False,
        cmd=lambda c: _step("cc.link"),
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

    # 8. 安装（always: 替换可执行文件不算可缓存动作）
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

    # 9. 运行时行为校验
    N.append(Node(
        name="rt.verify",
        desc="运行时行为校验（文件大小/写入读回/溢出报错/排序）",
        deps=["rt.obj", "AT-V2.exe"],
        side_effect=True,
        verify=_verify_rt_features,
        cmd=None,
    ))

    # 10. 自举收敛校验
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
        desc="回归 12 用例 + t1-t8（_accept.py）",
        deps=["AT-V2.exe", "rt.obj"],
        side_effect=True,
        cmd=lambda c: ["python", "_accept.py", "--no-size"],
    ))

    N.append(Node(
        name="errtests",
        desc="错误可诊断性 AL1-AL8（_accept_errors.py）",
        deps=["AT-V2.exe"],
        side_effect=True,
        cmd=lambda c: ["python", "_accept_errors.py"],
    ))

    N.append(Node(
        name="check",
        desc="完整验收（构建 + 不动点校验 + 快速回归 + 错误诊断 + 运行时行为）",
        deps=["tests.fast", "errtests", "rt.verify", "cc.converge"],
        cmd=None,
    ))

    N.append(Node(
        name="check.full",
        desc="旧口径完整验收（tests 走完整 _accept.py，含重复的自举链；≈24 分钟）",
        deps=["tests", "errtests", "rt.verify", "cc.converge"],
        cmd=None,
    ))

    N.append(Node(
        name="tests.fast",
        desc="快速回归 12 用例 + t1-t8（--fast：跳过自举链，索引用 cc.converge）",
        deps=["AT-V2.exe", "rt.obj"],
        side_effect=True,
        cmd=lambda c: ["python", "_accept.py", "--no-size", "--fast"],
    ))

    N.append(Node(
        name="gate",
        desc="迭代门禁：AT-V2.exe + rt.verify + tests.fast + errtests + pro.ab（不含收敛）",
        deps=["AT-V2.exe", "rt.verify", "tests.fast", "errtests", "pro.ab"],
        cmd=None,
    ))

    # 16. -pro 行为 A/B（产物行为不得因优化改变）
    N.append(Node(
        name="pro.ab",
        desc="-pro 挡位 A/B：带/不带 -pro 产物 stdout+退出码逐字节一致（测试/pro/*.at）",
        deps=["AT-V2.exe"],
        side_effect=True,
        cmd=lambda c: ["python", "_r_pro_ab.py"],
    ))

    # 普通模式与 -pro 的全量对比。
    N.append(Node(
        name="pro.all",
        desc="-pro 全量 A/B：测试/*.at 全部可自动化用例（排除交互/冻结/负向/包管理/网络/附加 obj），≈数分钟",
        deps=["AT-V2.exe"],
        side_effect=True,
        cmd=lambda c: ["python", "_r_pro_ab.py", "--all"],
    ))

    N.append(Node(
        name="syntax",
        desc="前端自检 AT-V2.exe -check self-hosted/atlv1.at（词法+解析+语义，实测 ≈60s）",
        inputs=cc_inputs(),
        side_effect=True,
        cmd=lambda c: [SEED, "-check", CC_ENTRY],
    ))

    # 18. dev 快车道
    N.append(Node(
        name="dev",
        desc="dev 快车道：AT-V2.exe + tests.fast（不含 cc.converge / rt.* / errtests）",
        deps=["AT-V2.exe", "tests.fast"],
        cmd=None,
    ))

    return N


# 别名: atcli build 默认目标
DEFAULT_TARGET = "AT-V2.exe"
ALL_TARGET = "check"
TEST_TARGETS = ["tests", "errtests"]
