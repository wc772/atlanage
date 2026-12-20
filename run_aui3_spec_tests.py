#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""按用例中的期望输出、退出码和编译诊断检查 AUI3。"""
import os
import re
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.abspath(__file__))
TD = os.path.join(ROOT, "测试")
SPEC = os.path.join(TD, "AUI3规格")
CC = os.path.join(ROOT, "AT-V2.exe")
OBJ = os.path.join(ROOT, "atl_aui3.obj")
LOG = os.path.join(ROOT, "_T2", "aui3_spec")

EXPECT_RE = re.compile(r"^\s*//\s*期望\s*[:：]\s*(.*?)\s*$")
EXPECT_ERR_RE = re.compile(r"^\s*//\s*期望错误\s*[:：]\s*(.*?)\s*$")
EXPECT_EXIT_RE = re.compile(r"^\s*//\s*期望退出\s*[:：]\s*(-?\d+)\s*$")
EXPECT_COMPILE_ERR_RE = re.compile(r"^\s*//\s*期望编译错误\s*[:：]\s*(.*?)\s*$")

# 去 GDI 之后，文本靠产物自带的嵌入字体渲染，所以每个产物编完要补一次字体资源。
# 子集字体（~200KB）与全字体渲染结果逐像素一致，避免 100+ 个产物各带 8MB。
try:
    sys.path.insert(0, os.path.join(ROOT, "工具"))
    import embed_font as _ef
except Exception:
    _ef = None


def embed_font_into(exe):
    if _ef is None:
        return
    try:
        font = _ef.ensure_subset()
        _ef.embed(exe, [(font, "Noto Sans SC")])
    except Exception as e:
        print("  [embed] 字体嵌入失败（文本将不可见）: %s" % (e,))


def cases():
    if not os.path.isdir(SPEC):
        return []
    out = []
    for f in sorted(os.listdir(SPEC)):
        if f.endswith(".at"):
            out.append(os.path.join(SPEC, f))
    return out


def expected_of(path):
    exp, err, code, comp_err = [], [], 0, []
    with open(path, "r", encoding="utf-8-sig", errors="replace") as fh:
        for line in fh:
            m = EXPECT_RE.match(line)
            if m and m.group(1):
                exp.append(m.group(1))
                continue
            m = EXPECT_ERR_RE.match(line)
            if m and m.group(1):
                err.append(m.group(1))
                continue
            m = EXPECT_EXIT_RE.match(line)
            if m:
                code = int(m.group(1))
                continue
            m = EXPECT_COMPILE_ERR_RE.match(line)
            if m and m.group(1):
                comp_err.append(m.group(1))
    return exp, err, code, comp_err


def short_error(text, n=6):
    keep = []
    for line in text.splitlines():
        s = line.strip()
        if not s:
            continue
        if s.startswith("[mem:") or s.startswith("[gcstat]") or s.startswith("gc_blocks="):
            continue
        keep.append(line.rstrip())
    return "\n".join(keep[-n:])


def main(argv):
    all_cases = cases()
    if not all_cases:
        print("没有找到 测试/AUI3规格/*.at")
        return 2
    if "--list" in argv:
        for c in all_cases:
            print(os.path.basename(c))
        return 0
    # 编号范围和文件名分别筛选。
    rng_val = None
    if "--range" in argv:
        k = argv.index("--range")
        if k + 1 < len(argv):
            rng_val = argv[k + 1]
    flt = [a for a in argv if not a.startswith("-") and a != rng_val]
    sel = [c for c in all_cases if not flt or any(x in os.path.basename(c) for x in flt)]
    # 编号范围和文件名分别筛选。
    if rng_val is not None:
        m = re.fullmatch(r"(\d+)[-:](\d+)", rng_val)
        if not m:
            print("--range 用法: --range 起-止（下标，含两端，0 起）")
            return 2
        lo, hi = int(m.group(1)), int(m.group(2))
        sel = sel[lo:hi + 1]
        print("[range] 第 %d..%d 例（共 %d）" % (lo, min(hi, len(all_cases) - 1), len(sel)))

    os.makedirs(LOG, exist_ok=True)
    results = []
    t0 = time.time()
    for src in sel:
        base = os.path.basename(src)
        stem = base[:-3]
        exe = os.path.join(os.path.dirname(src), stem + ".exe")
        if os.path.exists(exe):
            try:
                os.remove(exe)
            except OSError:
                pass
        print("=" * 78)
        print(f"[用例] {base}")
        exp, exp_err, exp_exit, comp_err = expected_of(src)
        # 编译
        cp = subprocess.run(
            [CC, "-exe", os.path.relpath(src, ROOT), os.path.relpath(OBJ, ROOT)],
            cwd=ROOT, capture_output=True, text=True,
            encoding="utf-8", errors="replace", timeout=180,
        )
        cerr = (cp.stdout or "") + "\n" + (cp.stderr or "")
        if not os.path.exists(exe):
            if comp_err and all(e in cerr for e in comp_err):
                print(f"  → PASS(负向编译) 期望错误: {len(comp_err)}")
                results.append((base, "PASS", exp, exp_err, [], cerr, exp_exit))
            else:
                print("  ❌ COMPILE 未产出 exe")
                print(short_error(cerr))
                miss = [e for e in comp_err if e not in cerr]
                results.append((base, "COMPILE", exp, exp_err, miss, cerr, exp_exit))
            continue
        if comp_err:
            print("  ❌ 期望编译错误但编译器产出了 exe")
            results.append((base, "FAIL", exp, exp_err, comp_err, "", exp_exit))
            continue
        embed_font_into(exe)
        # 运行（exe 目录用 ROOT：资源路径按工程根写）
        try:
            rp = subprocess.run(
                [exe], cwd=ROOT, capture_output=True, text=True,
                encoding="utf-8", errors="replace", timeout=30,
            )
        except subprocess.TimeoutExpired:
            print("  ❌ TIMEOUT 30s")
            results.append((base, "TIMEOUT", exp, exp_err, [], "", exp_exit))
            continue
        out = (rp.stdout or "") + "\n" + (rp.stderr or "")
        missing = [e for e in exp if e not in out]
        missing_err = [e for e in exp_err if e not in out]
        if rp.returncode != exp_exit:
            status = "RUNFAIL"
        elif missing or missing_err:
            status = "FAIL"
        else:
            status = "PASS"
        print(f"  → {status} exit={rp.returncode}/{exp_exit} 期望{len(exp)}+错误{len(exp_err)} 缺{len(missing)+len(missing_err)}")
        for e in missing:
            print(f"    缺: {e}")
        for e in missing_err:
            print(f"    缺错误: {e}")
        for e in comp_err:
            print(f"    缺编译错误: {e}")
        if status != "PASS":
            print(short_error(out))
        results.append((base, status, exp, exp_err, missing + missing_err + comp_err, out, exp_exit))

    elapsed = time.time() - t0
    print("=" * 78)
    from collections import Counter
    cnt = Counter(r[1] for r in results)
    print(f"规格用例 {len(results)}: " + " ".join(f"{k}={v}" for k, v in sorted(cnt.items())))
    print(f"耗时 {elapsed:.1f}s")
    # 汇总文件
    md = os.path.join(LOG, "_汇总.md")
    with open(md, "w", encoding="utf-8") as fh:
        fh.write("# AUI V3 规格用例（测试先行）\n\n")
        fh.write(f"时间: {time.strftime('%Y-%m-%d %H:%M:%S')}\n\n")
        fh.write("| 用例 | 状态 | 期望 | 错误期望 | 缺失 | 期望退出 |\n|---|---|---|---|---|---|\n")
        for base, st, exp, exp_err, miss, _, code in results:
            fh.write(f"| {base} | {st} | {len(exp)} | {len(exp_err)} | {len(miss)} | {code} |\n")
        fh.write("\n")
        for base, st, exp, exp_err, miss, out, code in results:
            if st == "PASS":
                continue
            fh.write(f"## {base} — {st}\n\n")
            for e in miss:
                fh.write(f"- 缺: `{e}`\n")
            fh.write("\n```\n" + short_error(out, 20) + "\n```\n\n")
    print(f"汇总: {md}")
    return 0 if not results or all(r[1] == "PASS" for r in results) else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
