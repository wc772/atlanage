#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""生成并规范化编译器自举所需的运行时汇编。"""
import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TMP = os.path.join(ROOT, ".atcache", "tmp")
sys.path.insert(0, ROOT)
from atcli_trim import run_trimmed
# 种子编译器: 与 atcli_project.SEED 保持一致（环境变量可覆盖，便于换种子验证）
SEED = os.environ.get("ATL_SEED") or os.environ.get("ATCLI_SEED") or "AT-V2.exe"


def _run(argv, **kw):
    return subprocess.run(argv, cwd=ROOT, timeout=1800, **kw)


def rt_asm():
    """运行时汇编生成：自举编译器 AT-V2.exe 编 self-hosted/atl_rt.at → _atl_build.asm。"""
    os.makedirs(TMP, exist_ok=True)
    build = os.path.join(ROOT, "_atl_build.asm")
    rt_src = os.path.join(ROOT, "self-hosted", "atl_rt.at")
    if os.path.exists(build):
        os.remove(build)

    if os.environ.get("ATL_RT_ASM", "").lower() == "atlc":
        r = _run(["atlc.exe", "--asm", rt_src], capture_output=True)
        if r.returncode != 0 or not os.path.exists(build):
            sys.stderr.write((r.stderr or b"").decode("utf-8", "replace")[-800:])
            return 1
        return 0

    from atcli_helpers.seed_source import source_for_seed
    rt_src = source_for_seed(ROOT, TMP, SEED, "atl_rt.at")
    with open(build, "wb") as fo:
        r = run_trimmed([SEED, rt_src], stdout=fo, cwd=ROOT, timeout=1800)
    if r.returncode != 0 or not os.path.exists(build) \
            or os.path.getsize(build) < 100000:
        errs = [l for l in (r.stderr or b"").decode("utf-8", "replace").splitlines()
                if "错误" in l or "杂鱼" in l]
        sys.stderr.write("\n".join(errs[:5]) or
                         "自举编译器生成运行时汇编失败 rc=%d" % r.returncode)
        return 1
    head = open(build, "rb").read(80).decode("utf-8", "replace")
    if "v1.0 generated assembly" not in head:
        sys.stderr.write("产物表头异常，疑似不是自举编译器的输出: %r" % head[:60])
        return 1
    return 0


def rt_norm():
    """规范化 _atl_build.asm → TMP/rt.asm（两种来源都必须跑）。"""
    os.makedirs(TMP, exist_ok=True)
    build = os.path.join(ROOT, "_atl_build.asm")
    if not os.path.exists(build):
        sys.stderr.write("缺少 _atl_build.asm（请先跑 rt.asm 步骤）\n")
        return 1

    work_dir = os.path.join(ROOT, TMP, "norm")
    shutil.rmtree(work_dir, ignore_errors=True)
    os.makedirs(work_dir, exist_ok=True)
    shutil.copy2(build, os.path.join(work_dir, "_atl_build.asm"))
    # 用绝对路径 + python(不是 sys.executable):
    # 绝对路径会被引擎 rebase 映射进沙箱; 而沙箱没有镜像解释器,
    # sys.executable 的绝对路径在沙箱里不存在 → 必须靠 PATH 解析 python。
    helper = os.path.join(ROOT, "atcli_helpers", "_atcli_step.py")
    for s in ("_strip_tmp.py", "_rt_fix.py"):
        r = subprocess.run(["python", helper, "sub:" + s], cwd=work_dir,
                           timeout=1800, capture_output=True)
        if r.returncode != 0:
            sys.stderr.write((r.stderr or b"").decode("utf-8", "replace")[-800:])
            return 1
    norm = open(os.path.join(work_dir, "_atl_build.asm"), "rb").read()
    if b"global __atl_gc_roots" in norm:
        sys.stderr.write("规范化失败：__atl_gc_roots 仍在（会抢占用户模块的根区间表）")
        return 1
    if b"global __atl_func_" in norm:
        sys.stderr.write("规范化失败：global __atl_func_ 仍在（会抢占用户函数表）")
        return 1
    shutil.copy2(os.path.join(work_dir, "_atl_build.asm"),
                 os.path.join(TMP, "rt.asm"))
    shutil.rmtree(work_dir, ignore_errors=True)
    return 0


def run_sub_script(name):
    """在指定工作目录执行辅助脚本。"""
    helper = os.path.join(ROOT, name)
    r = subprocess.run(["python", helper], timeout=1800, capture_output=True)
    if r.returncode != 0:
        sys.stderr.write((r.stderr or b"").decode("utf-8", "replace")[-800:])
        return 1
    return 0


def selfhost():
    """种子编译器 self-hosted/atlv1.at → TMP/cc.asm（汇编走 stdout，必须重定向）"""
    os.makedirs(TMP, exist_ok=True)
    dst = os.path.join(TMP, "cc.asm")
    # 两端产物才可比。
    flags = os.environ.get("ATL_CC_FLAGS", "").split()
    from atcli_helpers.seed_source import source_for_seed
    cc_src = source_for_seed(ROOT, TMP, SEED, "atlv1.at")
    with open(dst, "wb") as fo:
        r = run_trimmed(
            [SEED] + flags + [cc_src], stdout=fo, cwd=ROOT, timeout=1800)
    if r.returncode != 0:
        errs = [l for l in (r.stderr or b"").decode("utf-8", "replace").splitlines()
                if "杂鱼" in l]
        sys.stderr.write("\n".join(errs[:5]) or "自举编译失败")
        return 1
    if os.path.getsize(dst) < 8_000_000:
        sys.stderr.write("自举汇编过小: %d B\n" % os.path.getsize(dst))
        return 1
    return 0


def _boot_dir():
    """创建隔离目录并复制种子编译器和运行时。"""
    d = os.path.join(TMP, "boot")
    os.makedirs(d, exist_ok=True)
    seed = SEED if os.path.isabs(SEED) else os.path.join(ROOT, SEED)
    shutil.copy2(seed, os.path.join(d, "AT-V2_seed.exe"))
    shutil.copy2(os.path.join(ROOT, "atl_rt_boot.obj"),
                 os.path.join(d, "atl_rt.obj"))
    return d


def cc_obj():
    """用 stage-0 种子汇编 cc.asm → cc.obj（种子目录内自带稳定运行时）"""
    d = _boot_dir()
    src = os.path.join(TMP, "cc.asm")
    dst = os.path.join(TMP, "cc.obj")
    shutil.copy2(src, os.path.join(d, "cc.asm"))
    r = subprocess.run(
        [os.path.join(d, "AT-V2_seed.exe"), "-obj",
         os.path.join(d, "cc.asm"), "-out=" + dst],
        cwd=d, capture_output=True, timeout=1800)
    if r.returncode != 0 or not os.path.exists(dst):
        sys.stderr.write((r.stderr or b"").decode("utf-8", "replace")[-1200:])
        return 1
    return 0


def cc_link():
    """用 stage-0 种子 + 稳定运行时链接候选编译器"""
    d = _boot_dir()
    obj = os.path.join(TMP, "cc.obj")
    cand = os.path.join(TMP, "AT-V2_cand.exe")
    shutil.copy2(obj, os.path.join(d, "cc.obj"))
    r = subprocess.run(
        [os.path.join(d, "AT-V2_seed.exe"), "-link",
         os.path.join(d, "cc.obj"), "-out=" + cand],
        cwd=d, capture_output=True, timeout=1800)
    if r.returncode != 0 or not os.path.exists(cand):
        sys.stderr.write((r.stderr or b"").decode("utf-8", "replace")[-1200:])
        return 1
    return 0


def install():
    """把候选编译器安装为 AT-V2.exe —— 交付前先备份，安装后再复核一次"""
    cand = os.path.join(TMP, "AT-V2_cand.exe")
    if not os.path.exists(cand):
        sys.stderr.write("缺少候选编译器 %s\n" % cand)
        return 1
    n = os.path.getsize(cand)
    if n < 2_500_000:
        sys.stderr.write("候选过小 %d B —— 拒绝安装（疑似残缺链接）\n" % n)
        return 1
    cur = os.path.join(ROOT, "AT-V2.exe")
    if os.path.exists(cur):
        shutil.copy2(cur, os.path.join(ROOT, "AT-V2_good.exe"))   # 清理白名单内
    shutil.copy2(cand, cur)
    return 0


if __name__ == "__main__":
    fn = {"rt.asm": rt_asm, "rt.norm": rt_norm, "cc.asm": selfhost,
          "cc.obj": cc_obj, "cc.link": cc_link, "install": install}
    which = sys.argv[1] if len(sys.argv) > 1 else ""
    # 在指定工作目录运行辅助脚本。
    if which.startswith("sub:"):
        sys.exit(run_sub_script(which[4:]))
    if which not in fn:
        sys.stderr.write("用法: _atcli_step.py {%s}\n" % "|".join(fn))
        sys.exit(2)
    sys.exit(fn[which]())
