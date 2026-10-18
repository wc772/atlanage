#!/usr/bin/env python3

import os
import re
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TMP = os.path.join(ROOT, ".atcache", "tmp")
sys.path.insert(0, ROOT)
from atcli_trim import run_trimmed

SEED = os.environ.get("ATL_SEED") or os.environ.get("ATCLI_SEED") or "AT-V2.exe"


def rt_asm():

    os.makedirs(TMP, exist_ok=True)
    build = os.path.join(ROOT, "_atl_build.asm")
    rt_src = os.path.join(ROOT, "编译器", "atl_rt.at")
    if os.path.exists(build):
        os.remove(build)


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

    os.makedirs(TMP, exist_ok=True)
    build = os.path.join(ROOT, "_atl_build.asm")
    if not os.path.exists(build):
        sys.stderr.write("缺少 _atl_build.asm（请先跑 rt.asm 步骤）\n")
        return 1

    work_dir = os.path.join(ROOT, TMP, "norm")
    shutil.rmtree(work_dir, ignore_errors=True)
    os.makedirs(work_dir, exist_ok=True)
    dst = os.path.join(work_dir, "_atl_build.asm")
    shutil.copy2(build, dst)

    text = io.open(dst, encoding="utf-8", errors="replace").read()
    cut = text.find("; ===== __atl_main =====")
    if cut >= 0:
        stop = text.find("section .data", cut)
        if stop > cut:
            text = text[:cut] + text[stop:]
    text = re.sub(r"^global __atl_func_\d+[ \t]*\r?\n", "", text, flags=re.M)
    g = text.find("global __atl_gc_roots")
    if g >= 0:
        stop = text.find("section", g)
        if stop > g:
            text = text[:g] + text[stop:]
    defs = set(re.findall(r"^([A-Za-z_.][A-Za-z0-9_.]*):\s", text, flags=re.M))
    kept = []
    for line in text.split("\n"):
        parts = line.split()
        if parts and parts[0] == "extern" and len(parts) > 1 and parts[1] in defs:
            continue
        kept.append(line)
    io.open(dst, "w", encoding="utf-8", newline="").write("\n".join(kept))

    norm = open(dst, "rb").read()
    if b"global __atl_gc_roots" in norm:
        sys.stderr.write("规范化失败：__atl_gc_roots 仍在")
        return 1
    if b"global __atl_func_" in norm:
        sys.stderr.write("规范化失败：global __atl_func_ 仍在")
        return 1
    shutil.copy2(dst, os.path.join(TMP, "rt.asm"))
    shutil.rmtree(work_dir, ignore_errors=True)
    return 0

def selfhost():

    os.makedirs(TMP, exist_ok=True)
    dst = os.path.join(TMP, "cc.asm")

    flags = os.environ.get("ATL_CC_FLAGS", "").split()
    cc_src = os.path.join(ROOT, "编译器", "atlv1.at")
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

def install():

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
        shutil.copy2(cur, os.path.join(ROOT, "AT-V2_good.exe"))
    shutil.copy2(cand, cur)
    return 0

if __name__ == "__main__":
    fn = {"rt.asm": rt_asm, "rt.norm": rt_norm, "cc.asm": selfhost, "install": install}
    which = sys.argv[1] if len(sys.argv) > 1 else ""
    if which not in fn:
        sys.stderr.write("用法: _atcli_step.py {%s}\n" % "|".join(fn))
        sys.exit(2)
    sys.exit(fn[which]())
