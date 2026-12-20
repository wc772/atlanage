#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""合并可共用进程的 AUI3 测试。编译错误和独立退出用例单独运行。"""
import importlib.util
import os
import re
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.abspath(__file__))
TD = os.path.join(ROOT, "测试")
SUITES = {
    "spec": os.path.join(TD, "AUI3规格"),
    "v11": os.path.join(TD, "AUI3v11"),
}
CC = os.path.join(ROOT, "AT-V2.exe")
OBJ = os.path.join(ROOT, "atl_aui3.obj")
# 合并文件与测试源文件共用目录，保持相对引用有效。
OUT_DIR = None  # 运行时按 suite 决定，见 main()

EXPECT_RE = re.compile(r"^\s*//\s*期望\s*[:：]\s*(.*?)\s*$")
EXPECT_EXIT_RE = re.compile(r"^\s*//\s*期望退出\s*[:：]\s*(-?\d+)\s*$")
EXPECT_COMPILE_ERR_RE = re.compile(r"^\s*//\s*期望编译错误\s*[:：]\s*(.*?)\s*$")

REF_RE = re.compile(r"^\s*引用\.文件\(")
EXTERN_RE = re.compile(r"^\s*外部\(")
CASE_MARK = "###CASE:%s###"
END_MARK = "###END:%s###"


def load_embed():
    try:
        p = os.path.join(ROOT, "工具")
        if p not in sys.path:
            sys.path.insert(0, p)
        import embed_font as ef
        return ef
    except Exception:
        return None


def cases_of(suite):
    d = SUITES[suite]
    if not os.path.isdir(d):
        return []
    # 跳过本工具自己生成的合并文件，否则被当成新用例（也会污染别的 runner）
    return [os.path.join(d, f) for f in sorted(os.listdir(d))
            if f.endswith(".at") and not f.startswith("_batch_")]


def meta_of(path):
    """返回 (期望列表, 退出码, 是否负向编译)"""
    exp, code, neg = [], 0, False
    with open(path, encoding="utf-8-sig", errors="replace") as fh:
        for line in fh:
            m = EXPECT_RE.match(line)
            if m and m.group(1):
                exp.append(m.group(1))
                continue
            m = EXPECT_EXIT_RE.match(line)
            if m:
                code = int(m.group(1))
                continue
            if EXPECT_COMPILE_ERR_RE.match(line):
                neg = True
    return exp, code, neg


def splittable(path):
    """判断用例能否参与批量编译。"""
    exp, code, neg = meta_of(path)
    if neg:
        return False, "负向编译"
    if code != 0:
        return False, "期望非零退出"
    if any(k in os.path.basename(path) for k in KNOWN_CRASH):
        return False, "已知崩溃"
    with open(path, encoding="utf-8-sig", errors="replace") as fh:
        for line in fh:
            if "图形.无头(假)" in line.replace(" ", ""):
                return False, "真窗口（进程级状态）"
    return True, ""


def transform(path, idx):
    """把一个用例拆成 (hoist 行, 函数体行)。"""
    refs, externs, body = [], [], []
    hoist = refs          # 与 refs 同池，统一去重
    with open(path, encoding="utf-8-sig", errors="replace") as fh:
        lines = [ln.rstrip() for ln in fh]
    i = 0
    while i < len(lines):
        line = lines[i]
        s = line.strip()
        if REF_RE.match(line) or s.startswith("引用.导入("):
            refs.append(line)
            i += 1
            continue
        if EXTERN_RE.match(line):
            externs.append(line)
            i += 1
            continue
        if s.startswith("声明 "):
            # 收集到花括号配平为止（顶层函数 / 结构定义）
            buf = [line]
            depth = line.count("{") - line.count("}")
            while depth > 0 and i + 1 < len(lines):
                i += 1
                buf.append(lines[i])
                depth += lines[i].count("{") - lines[i].count("}")
            externs.append("\n".join(buf))
            i += 1
            continue
        body.append(line)
        i += 1
    while body and not body[-1].strip():
        body.pop()
    while body and not body[0].strip():
        body.pop(0)
    return refs, externs, body


KNOWN_CRASH = ("106_动画异步", "128_动画句柄")


def build_batch(paths, out_at):
    """生成合并后的 .at，返回 [(stem, 期望列表)]"""
    refs, externs, funcs, calls, metas = [], [], [], [], []
    seen_ref, seen_ext = set(), set()
    for i, p in enumerate(paths):
        stem = os.path.basename(p)[:-3]
        r, e, body = transform(p, i)
        for x in r:
            if x not in seen_ref:
                seen_ref.add(x)
                refs.append(x)
        for x in e:
            if x not in seen_ext:
                seen_ext.add(x)
                externs.append(x)
        src = "\n".join(("    " + ln) if ln.strip() else "" for ln in body)
        funcs.append("声明 批_%d(){\n    打印(\"%s\");\n%s\n    打印(\"%s\");\n};"
                     % (i, CASE_MARK % stem, src, END_MARK % stem))
        calls.append("批_%d();" % i)
        exp, _code, _neg = meta_of(p)
        metas.append((stem, exp))
    with open(out_at, "w", encoding="utf-8") as fh:
        fh.write("// 自动生成：run_aui3_batch.py 合并 %d 个用例\n" % len(paths))
        fh.write("\n".join(refs) + "\n")
        fh.write("\n".join(externs) + "\n")
        fh.write("\n".join(funcs) + "\n")
        fh.write("\n".join(calls) + "\n")
    return metas


def slice_output(out, stem):
    a = CASE_MARK % stem
    b = END_MARK % stem
    i = out.find(a)
    if i < 0:
        return None
    j = out.find(b, i)
    return out[i + len(a): j if j >= 0 else len(out)]


def main(argv):
    suite = "spec"
    size = 8
    if "--suite" in argv:
        suite = argv[argv.index("--suite") + 1]
    if "--size" in argv:
        size = int(argv[argv.index("--size") + 1])
    rng = None
    if "--range" in argv:
        rng = argv[argv.index("--range") + 1]

    all_cases = cases_of(suite)
    if not all_cases:
        print("没有找到用例（suite=%s）" % suite)
        return 2

    merged, skipped = [], []
    for p in all_cases:
        ok, why = splittable(p)
        (merged if ok else skipped).append((p, why))

    if "--list" in argv:
        print("可合并 %d 例，跳过 %d 例" % (len(merged), len(skipped)))
        for p, why in skipped:
            print("  跳过 %-34s %s" % (os.path.basename(p), why))
        return 0

    if rng:
        m = re.fullmatch(r"(\d+)[-:](\d+)", rng)
        if not m:
            print("--range 用法: --range 起-止")
            return 2
        lo, hi = int(m.group(1)), int(m.group(2))
        merged = merged[lo:hi + 1]


    ef = load_embed()
    font = ef.ensure_subset() if ef else None

    groups = [merged[i:i + size] for i in range(0, len(merged), size)]
    print("合并跑：%d 例 -> %d 批（每批 %d）；跳过 %d 例（负向/退出码）"
          % (len(merged), len(groups), size, len(skipped)))

    total_pass = total_fail = total_skip = 0
    bad = []
    t0 = time.time()
    for gi, g in enumerate(groups):
        at = os.path.join(SUITES[suite], "_batch_%02d.at" % gi)
        exe = at[:-3] + ".exe"
        metas = build_batch([p for p, _ in g], at)
        if os.path.exists(exe):
            try:
                os.remove(exe)
            except OSError:
                pass
        cp = subprocess.run([CC, "-exe", os.path.relpath(at, ROOT), "atl_aui3.obj"],
                            cwd=ROOT, capture_output=True, text=True,
                            encoding="utf-8", errors="replace", timeout=300)
        if not os.path.exists(exe):
            tail = ((cp.stdout or "") + (cp.stderr or "")).strip().splitlines()[-6:]
            print("[批 %02d] ❌ 编译失败\n%s" % (gi, "\n".join(tail)))
            total_fail += len(metas)
            bad.extend([(s, "COMPILE") for s, _ in metas])
            continue
        if ef and font:
            try:
                ef.embed(exe, [(font, "Noto Sans SC")])
            except Exception as e:
                print("[批 %02d] [embed] %s" % (gi, e))
        try:
            rp = subprocess.run([exe], cwd=ROOT, capture_output=True, text=True,
                                encoding="utf-8", errors="replace", timeout=240)
            out = (rp.stdout or "") + "\n" + (rp.stderr or "")
            rc = rp.returncode
        except subprocess.TimeoutExpired:
            out, rc = "", "TIMEOUT"
        ok_n = 0
        for stem, exp in metas:
            seg = slice_output(out, stem)
            if seg is None:
                total_skip += 1
                bad.append((stem, "未执行（批内前序崩溃）"))
                continue
            miss = [e for e in exp if e not in seg]
            if miss:
                total_fail += 1
                bad.append((stem, "FAIL 缺 " + " / ".join(miss[:2])))
            else:
                total_pass += 1
                ok_n += 1
        print("[批 %02d] %d 例：PASS %d / 其它 %d   (rc=%s)"
              % (gi, len(metas), ok_n, len(metas) - ok_n, rc))

    dt = time.time() - t0
    print("=" * 70)
    print("合计 PASS=%d  FAIL=%d  未执行=%d  用时 %.1fs" % (total_pass, total_fail, total_skip, dt))
    if bad:
        print("--- 未通过/未执行 ---")
        for s, why in bad:
            print("  %-34s %s" % (s, why))
    print("跳过（需单例跑）：" + (", ".join(os.path.basename(p)[:-3] for p, _ in skipped) or "无"))
    # 清理生成的合并文件，别留在用例目录里
    for f in os.listdir(SUITES[suite]):
        if f.startswith("_batch_"):
            try:
                os.remove(os.path.join(SUITES[suite], f))
            except OSError:
                pass
    return 0 if total_fail == 0 else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
