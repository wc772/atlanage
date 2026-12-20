#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""检查编译器自举、运行时和语言用例。"""
from __future__ import annotations

import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
import shutil
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TAG = "ACC"
EXE_NAME = "AT-V2.exe"
BASELINE_NAME = "_基线.json"
SELFHOST_SRC = "self-hosted/atlv1.at"
MAXGEN = 5

MIN_CC_EXE = 2_500_000

# 尺寸基线字段（asm/obj/link）——仅用于"代际漂移"观察，--no-size 时不比较
BASE_KEYS = ("asm", "obj", "link")

REGRESSION = [
    ("01_算术与优先级",
     '设 a = 6;\n设 b = 7;\n打印("R=" + (a * b + 1));\n',
     "R=43"),
    ("02_整数截断除法",
     '打印((-7 / 2) + " " + (-7 % 2) + " " + (-9 % 4));\n',
     "-3 -1 -1"),
    ("03_字符串长度与中文",
     '设 s = "你好世界";\n打印("N=" + s.长度);\n',
     "N=4"),
    ("04_字符串方法modcall",
     '打印("C=" + 字符串.包含("hello", "ell"));\n',
     "C=true"),
    ("05_循环累加",
     '设 i = 1;\n设 s = 0;\n假如(i <= 100){ s = s + i; i = i + 1; };\n打印("S=" + s);\n',
     "S=5050"),
    ("06_递归阶乘",
     '声明 阶乘(n){\n    如果(n <= 1){ 返回值 1; };\n    返回值 n * 阶乘(n - 1);\n};\n'
     '打印("F=" + 阶乘(10));\n',
     "F=3628800"),
    ("07_原生列表排序",
     '设 L = [5, 3, 9, 1];\nL.排序();\n'
     '设 r = L.获取(0) * 1000 + L.获取(1) * 100 + L.获取(2) * 10 + L.获取(3);\n'
     '打印("R=" + r);\n',
     "R=1359"),
    ("08_格式化打印",
     '打印("%04d|%x|%.2f", 7, 255, 3.14159);\n',
     "0007|ff|3.14"),
    ("09_数学modcall",
     '打印("A=" + 数学.绝对值(-5) + " M=" + 数学.最大值(3, 9));\n',
     "A=5 M=9"),
    ("10_大整数边界",
     '设 a = 4611686018427387904;\n打印("B=" + (a / 2));\n',
     "B=2305843009213693952"),
    ("11_位运算",
     '设 a = 0xFF;\n'
     '打印("BT=" + (a & 0x0F) + " " + (a | 0x100) + " " + (a ^ 0xFF)'
     ' + " " + (1 << 4) + " " + (4096 >> 4));\n',
     "BT=15 511 0 16 256"),
    ("12_文件写入读回",
     '设 h = 文件.创建("f.txt");\n文件.写入(h, "WROTE");\n文件.关闭(h);\n'
     '打印("FS=" + 文件大小("f.txt"));\n打印("FR=" + 文件.读取("f.txt"));\n',
     "FS=5\nFR=WROTE"),
]

TFIX = [("t1_format", 0), ("t2_parse_crash", 1), ("t3_argv", 0), ("t4_str", 0),
        ("t5_lex", 0), ("t6_fmt", 0), ("t7_pad", 0), ("t8_pad2", 0)]
TFIX_DIRS = ("_regression", os.path.join("atlanage", "回归测试"))

_MEM_RE = re.compile(r"^\[mem:")


# 基础工具
def meaningful(text):
    """去掉 `[mem: ...]` 这类工作集噪音后的有效行（空行也算噪音）。"""
    if not text:
        return []
    return [ln for ln in text.replace("\r\n", "\n").splitlines()
            if ln.strip() and not _MEM_RE.match(ln)]


def size_of(path):
    return os.path.getsize(path) if os.path.exists(path) else 0


def md5_short(path, limit=64 << 20):
    if not os.path.exists(path):
        return "-"
    h = hashlib.md5()
    with open(path, "rb") as f:
        while True:
            b = f.read(1 << 20)
            if not b:
                break
            h.update(b)
            limit -= len(b)
            if limit <= 0:      # 只读前 64MB；尺寸已由别处核对
                break
    return h.hexdigest()[:12]


def norm_out(text):
    return text.replace("\r\n", "\n").strip()


def resolve_cc():
    """被测编译器: 默认 <仓库根>/AT-V2.exe；ATL_TEST_CC 覆盖。

    返回 (绝对路径, 来源说明)。
    """
    raw = (os.environ.get("ATL_TEST_CC") or "").strip()
    if not raw:
        return os.path.join(HERE, EXE_NAME), "默认（仓库根 AT-V2.exe）"
    p = raw if os.path.isabs(raw) else os.path.join(HERE, raw)
    return os.path.abspath(os.path.normpath(p)), "ATL_TEST_CC 覆盖"


def resolve_min_cc_size(argv_min=None):
    if argv_min is not None:
        return argv_min
    raw = (os.environ.get("ATL_TEST_MIN_CC_SIZE") or "").strip()
    if raw:
        try:
            return int(raw)
        except ValueError:
            pass
    return MIN_CC_EXE


def find_fixture(name):
    """在候选目录里找 tN 夹具；返回 (相对仓库根的路径, 绝对路径) 或 (None, None)。"""
    for d in TFIX_DIRS:
        p = os.path.join(HERE, d, name + ".at")
        if os.path.exists(p):
            return "/".join(p.replace("\\", "/").split("/")[-2:]), p
    return None, None


def _ensure_here_on_path():
    if HERE not in sys.path:
        sys.path.insert(0, HERE)


def run_capture(argv, cwd, timeout=300):
    """跑一条命令并收集 stdout/stderr（字节→utf-8）。返回 (rc, out, err)。"""
    try:
        r = subprocess.run(argv, cwd=cwd, stdin=subprocess.DEVNULL,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           timeout=timeout)
        return (r.returncode,
                r.stdout.decode("utf-8", "replace"),
                r.stderr.decode("utf-8", "replace"))
    except subprocess.TimeoutExpired:
        return -999, "", "<timeout %ss>" % timeout
    except FileNotFoundError as e:
        return -998, "", "找不到可执行文件: %s" % e


def compile_to_asm(exe, src_abs, dst, timeout=1800):
    """整链最重的一步（大汇编）：写文件句柄 + 周期性 working-set trim，防内存墙。"""
    _ensure_here_on_path()
    with open(dst, "wb") as fo:
        try:
            from atcli_trim import run_trimmed
        except Exception as e:      # atcli_trim 在仓库根，正常情况下一定可导入
            print("   !! atcli_trim 不可用(%s)，退化为普通 subprocess" % e)
            try:
                r = subprocess.run([exe, src_abs], cwd=HERE, stdout=fo,
                                   stderr=subprocess.PIPE, timeout=timeout)
                return r.returncode
            except subprocess.TimeoutExpired:
                return -999
        try:
            return run_trimmed([exe, src_abs], stdout=fo, cwd=HERE,
                               timeout=timeout).returncode
        except subprocess.TimeoutExpired:
            return -999


def compiler_gate(cc, min_size, tmp):
    """(可用?, 说明)。"""
    if not os.path.exists(cc):
        return False, "不存在: %s" % cc
    n = size_of(cc)
    if min_size and n < min_size:
        return False, ("产物仅 %s B（< %s B，疑似残缺链接：缺运行时）"
                       % (format(n, ","), format(min_size, ",")))
    src = os.path.join(tmp, "gate.at")
    exe = os.path.join(tmp, "gate.exe")
    with open(src, "w", encoding="utf-8", newline="") as f:
        f.write('打印("ok");\n')
    if os.path.exists(exe):
        os.remove(exe)
    rc, _o, err = run_capture([cc, "-exe", src, "-out=" + exe], tmp, 300)
    if not os.path.exists(exe):
        return False, "无法编译小程序 rc=%s %s" % (
            rc, " ".join(meaningful(err))[-160:])
    rc2, out, err2 = run_capture([exe], tmp, 120)
    if norm_out(out) != "ok" or rc2 != 0:
        return False, "小程序输出 %r (rc=%s，期望 'ok'/0)" % (norm_out(out), rc2)
    return True, "OK"


# [1] 自举链
def selfhost_chain(cc, tmp, baseline, no_size, result):
    """1a 汇编 / 1b -obj / 1c -link / 1d 多代不动点。返回失败原因列表。"""
    fails = []
    src_rel = (os.environ.get("ATL_ACCEPT_SELFHOST_SRC") or SELFHOST_SRC).strip()
    if src_rel != SELFHOST_SRC:
        print("   !! 自举源被 ATL_ACCEPT_SELFHOST_SRC 覆盖为 %r（仅供自测，不代表真实验收）"
              % src_rel)
    src_abs = os.path.join(HERE, src_rel.replace("/", os.sep))
    if not os.path.exists(src_abs):
        return ["自举源不存在: %s" % src_rel]

    def cmp_field(name, got, want):
        if want is None or no_size:
            print("   %-14s %s B  (无尺寸基线)" % (name, format(got, ",")))
        elif got == want:
            print("   %-14s %s B  OK" % (name, format(got, ",")))
        else:
            print("   %-14s %s B  与基线 %s 差 %+d  <<<<<"
                  % (name, format(got, ","), format(want, ","), got - want))
            fails.append("%s 尺寸与基线不符（%+d B）" % (name, got - want))

    # 1a 自举汇编
    a0 = os.path.join(tmp, "_%s_g0.asm" % TAG)
    c1 = compile_to_asm(cc, src_abs, a0, 1800)
    s1 = size_of(a0)
    result["asm"] = s1
    print("1a 自举汇编 exit=%s（%s B）" % (c1, format(s1, ",")))
    if c1 != 0:
        fails.append("1a 自举汇编失败 exit=%s" % c1)
        if not os.path.exists(a0) or s1 == 0:
            return fails
    cmp_field("asm", s1, (baseline or {}).get("asm"))

    # 1b -obj
    o0 = os.path.join(tmp, "_%s_g0.obj" % TAG)
    rc, _o, err = run_capture([cc, "-obj", a0, "-out=" + o0], tmp, 900)
    s2 = size_of(o0)
    result["obj"] = s2
    print("1b -obj        exit=%s（%s B）" % (rc, format(s2, ",")))
    if rc != 0 or s2 == 0:
        fails.append("1b -obj 失败 rc=%s %s" % (rc, " ".join(meaningful(err))[-160:]))
    cmp_field("obj", s2, (baseline or {}).get("obj"))

    # 1c -link
    e1 = os.path.join(tmp, "_%s_g1.exe" % TAG)
    rc, _o, err = run_capture([cc, "-link", o0, "-out=" + e1], tmp, 900)
    s3 = size_of(e1)
    result["link"] = s3
    print("1c -link       exit=%s（%s B）" % (rc, format(s3, ",")))
    if rc != 0 or s3 == 0:
        fails.append("1c -link 失败 rc=%s %s" % (rc, " ".join(meaningful(err))[-160:]))
    cmp_field("link", s3, (baseline or {}).get("link"))

    # 1d 多代不动点
    print("1d 多代自举收敛检查（最多 %d 代）..." % MAXGEN)
    prev_asm, prev_exe = a0, cc
    converged, genno = False, 0
    for i in range(1, MAXGEN + 1):
        ai = os.path.join(tmp, "_%s_g%d.asm" % (TAG, i))
        rc = compile_to_asm(prev_exe, src_abs, ai, 1800)
        ni = size_of(ai)
        oi = os.path.join(tmp, "_%s_g%d.obj" % (TAG, i))
        ei = os.path.join(tmp, "_%s_g%d.exe" % (TAG, i))
        run_capture([prev_exe, "-obj", ai, "-out=" + oi], tmp, 900)
        run_capture([cc, "-link", oi, "-out=" + ei], tmp, 900)
        if rc != 0 or ni == 0:
            print("   [代 %d] 编译失败 exit=%s  <<<<<" % (i, rc))
            fails.append("1d 第 %d 代编译失败 exit=%s" % (i, rc))
            break
        same = (size_of(prev_asm) == ni and
                open(prev_asm, "rb").read() == open(ai, "rb").read())
        print("   [代 %d] asm=%s B  exe=%s B  %s"
              % (i, format(ni, ","), format(size_of(ei), ","),
                 "与前代一致 => 收敛 OK" if same else
                 "与前代差 %+d B" % (ni - size_of(prev_asm))))
        if same:
            converged, genno = True, i
            break
        prev_asm, prev_exe = ai, ei
    result["converged"] = converged
    result["gen"] = genno
    if not converged and not any(f.startswith("1d") for f in fails):
        print("   !! %d 代内未收敛  <<<<<" % MAXGEN)
        fails.append("%d 代内未收敛" % MAXGEN)
    return fails


def run_regression(cc, tmp, result):
    """逐条 编译 → 运行 → 核对 stdout/stderr。返回 (pass, fail)。"""
    npass = nfail = 0
    rows = []
    for name, src, want_out in REGRESSION:
        safe = "reg_%s" % name.split("_")[0]
        p = os.path.join(tmp, safe + ".at")
        e = os.path.join(tmp, safe + ".exe")
        with open(p, "w", encoding="utf-8", newline="") as f:
            f.write(src)
        if os.path.exists(e):
            os.remove(e)
        rc, _o, cerr = run_capture([cc, "-exe", p, "-out=" + e], tmp, 300)
        why = ""
        if rc != 0 or not os.path.exists(e):
            why = "编译失败 rc=%s %s" % (rc, " ".join(meaningful(cerr))[-200:])
        else:
            rrc, out, rerr = run_capture([e], tmp, 180)
            mout, merr = norm_out(out), meaningful(rerr)
            if rrc != 0:
                why = "退出码 %s（期望 0）%s" % (rrc, " ".join(merr)[-200:])
            elif merr:
                why = "stderr 有非错误噪音: %s" % " ".join(merr)[:200]
            elif mout != want_out:
                why = "stdout %r != 期望 %r" % (mout[:200], want_out)
        if why:
            nfail += 1
            print("   FAIL %-16s %s" % (name, why))
        else:
            npass += 1
            print("   PASS %-16s %r" % (name, want_out))
        rows.append({"name": name, "ok": not why, "why": why,
                     "want": want_out})
    result["reg_cases"] = rows
    return npass, nfail


# [3] t1-t8
def run_tfix(cc, allow_missing, result):
    npass = nfail = nskip = 0
    rows = []
    for name, want_rc in TFIX:
        rel, abs_p = find_fixture(name)
        if abs_p is None:
            # 只有显式 --allow-missing 才降级为 SKIP。
            if allow_missing:
                nskip += 1
                verdict, why = "skip", "夹具缺失"
                print("   SKIP   %-16s 夹具缺失（%s）"
                      % (name, " / ".join(TFIX_DIRS)))
            else:
                nfail += 1
                verdict, why = "fail", "夹具缺失"
                print("   FAIL   %-16s 夹具缺失（%s）"
                      % (name, " / ".join(TFIX_DIRS)))
            rows.append({"name": name, "verdict": verdict,
                         "why": why, "want_rc": want_rc})
            continue
        rc, out, err = run_capture([cc, rel], HERE, 180)
        mout, merr = len(norm_out(out)), meaningful(err)
        why = ""
        if rc != want_rc:
            why = "退出码 %s（期望 %s）" % (rc, want_rc)
        elif want_rc == 0:
            # 防止"啥都没干就 exit 0"：正常用例必须真产出汇编
            if mout == 0:
                why = "stdout 空（期望产出汇编）"
            elif merr:
                why = "stderr 有非错误噪音: %s" % " ".join(merr)[:160]
        else:
            if not merr:
                why = "失败但 stderr 无诊断"
            elif not any(k in "\n".join(merr) for k in
                         ("语法错误", "语义错误", "链接错误", "汇编错误", "运行时错误")):
                why = "诊断缺少错误类型: %s" % " ".join(merr)[:160]
        if why:
            nfail += 1
            print("   FAIL   %-16s %s" % (name, why))
        else:
            npass += 1
            print("   PASS   %-16s exit=%s（%d B）" % (name, rc, mout))
        rows.append({"name": name, "verdict": "fail" if why else "pass",
                     "why": why, "want_rc": want_rc, "rc": rc, "path": rel})
    result["t18_cases"] = rows
    return npass, nfail, nskip


# main
def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    if "--help" in argv or "-h" in argv:
        print(__doc__)
        return 0

    fast = "--fast" in argv
    no_size = "--no-size" in argv
    set_base = "--set-baseline" in argv
    allow_missing = "--allow-missing" in argv
    min_size = None
    json_path = None
    for i, a in enumerate(argv):
        if a == "--min-cc-size" and i + 1 < len(argv):
            try:
                min_size = int(argv[i + 1])
            except ValueError:
                print("!! --min-cc-size 需要整数: %r" % argv[i + 1])
                return 2
        elif a.startswith("--min-cc-size="):
            try:
                min_size = int(a.split("=", 1)[1])
            except ValueError:
                print("!! --min-cc-size= 需要整数: %r" % a)
                return 2
        elif a == "--json" and i + 1 < len(argv):
            json_path = argv[i + 1]
        elif a.startswith("--json="):
            json_path = a.split("=", 1)[1]
    min_size = resolve_min_cc_size(min_size)

    cc, cc_src = resolve_cc()
    baseline = None
    base_path = os.path.join(HERE, BASELINE_NAME)
    if not set_base and os.path.exists(base_path):
        try:
            with open(base_path, encoding="utf-8") as f:
                baseline = json.load(f)
        except (OSError, ValueError) as e:
            print("!! 基线 %s 读取失败（忽略）: %s" % (BASELINE_NAME, e))
            baseline = None

    tmp = tempfile.mkdtemp(prefix="atl_accept_")
    result = {"cc": cc, "cc_source": cc_src, "cc_size": size_of(cc),
              "cc_md5": md5_short(cc), "fast": fast, "no_size": no_size,
              "tmp": tmp}
    t0 = time.time()
    fails = []
    try:
        print("=== [0] 被测编译器 %s（%s B, md5 %s）==="
              % (cc, format(size_of(cc), ","), md5_short(cc)))
        print("=== 编译器来源: %s ===" % cc_src)
        print("=== 临时目录: %s ===" % tmp)

        ok, why = compiler_gate(cc, min_size, tmp)
        print("=== 编译器完整性闸门: %s（%s）===" % ("通过" if ok else "失败", why))
        if not ok:
            print(">>> 被测编译器不可用，验收结论无意义，直接判失败 <<<")
            print("    恢复办法: 用历史可用的 AT-V2.exe 覆盖后重跑；"
                  "或用 ATL_TEST_CC 指向可用编译器")
            result["passed"] = False
            result["failures"] = ["编译器不可用: " + why]
            result["elapsed_s"] = round(time.time() - t0, 1)
            _write_json(json_path, result)
            return 2

        # 自举链
        if fast:
            print("=== [1] 自举链：--fast 跳过（该项由 cc.converge 覆盖）===")
            result["selfhost_skipped"] = True
        else:
            print("=== [1] 自举链 ===")
            result["selfhost_skipped"] = False
            fails += selfhost_chain(cc, tmp, baseline, no_size, result)

        print("=== [2] 回归 %d 用例 ===" % len(REGRESSION))
        rp, rf = run_regression(cc, tmp, result)
        print("回归 PASS=%d FAIL=%d" % (rp, rf))
        result["reg_pass"], result["reg_fail"] = rp, rf
        if rf:
            fails.append("回归失败 %d 条" % rf)

        # t1-t8
        print("=== [3] t1-t8 ===")
        tp, tf, ts = run_tfix(cc, allow_missing, result)
        print("t1-t8 PASS=%d FAIL=%d SKIP=%d" % (tp, tf, ts))
        result["t18_pass"], result["t18_fail"], result["t18_skip"] = tp, tf, ts
        if tf:
            fails.append("t1-t8 失败 %d 条" % tf)

        result["passed"] = not fails
        result["failures"] = fails
        result["elapsed_s"] = round(time.time() - t0, 1)

        print("===================================")
        print(">>> 验收通过 <<<" if not fails else ">>> 验收有失败 <<<")
        for f in fails:
            print("    - " + f)
        print("耗时 %.1f s" % result["elapsed_s"])

        if set_base:
            rec = {k: result.get(k) for k in BASE_KEYS}
            rec["_说明"] = ("基线由 _accept.py --set-baseline 于 %s 记录（编译器 %s）"
                            % (time.strftime("%Y-%m-%d %H:%M"), result["cc_md5"]))
            with open(base_path, "w", encoding="utf-8") as f:
                json.dump(rec, f, ensure_ascii=False, indent=1)
            print("已写入基线 %s" % base_path)

        _write_json(json_path, result)
        return 0 if not fails else 1
    finally:
        if os.environ.get("ATL_ACCEPT_KEEP") == "1":
            print("(ATL_ACCEPT_KEEP=1：保留临时目录 %s)" % tmp)
        else:
            shutil.rmtree(tmp, ignore_errors=True)


def _write_json(path, result):
    if not path:
        return
    try:
        with open(path, "w", encoding="utf-8") as f:
            json.dump(result, f, ensure_ascii=False, indent=1)
        print("(机器可读结果已写入 %s)" % path)
    except OSError as e:
        print("!! 写入 %s 失败: %s" % (path, e))


if __name__ == "__main__":
    sys.exit(main())
