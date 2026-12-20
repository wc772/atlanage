#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""检查编译失败时的退出码、诊断位置和错误信息。"""
from __future__ import annotations

import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
EXE_NAME = "AT-V2.exe"

# 场景表: (名称, 源码, 期望阶段, 期望错误类型关键字)
#   期望阶段: "compile"     → 编译期必须失败
#             "run-fault"   → 必须产出 exe, 且运行期失败
#             "fault-diag"  → 编译期能定则编译期失败, 否则运行期必须给出诊断且非零退出
#             "ok"          → 合法程序, 必须编译+运行成功
SCEN = [
    # 编译期: 语法
    ("语法_括号不配对",   '打印("abc";\n',                        "compile", "语法"),
    ("语法_缺右花括号",   '声明 f(){\n    返回值 1;\n',            "compile", "语法"),
    ("语法_乱码token",    '@#$%^&\n',                             "compile", "语法"),
    ("语法_关键字错位",   '如果 打印("x");\n',                     "compile", "语法"),
    ("语法_未闭合字符串",  '打印("abc);\n',                        "compile", "语法"),
    ("语法_空文件",       '',                                     "compile", None),
    ("语法_只有注释",     '// 空的\n',                             "compile", None),
    ("语义_类不存在",     '设 x = 创建 不存在的类();\n打印(x);\n',  "compile", "语义"),
    ("语义_重复声明",     '声明 f(){ 返回值 1; };\n声明 f(){ 返回值 2; };\n打印(f());\n', "compile", "语义"),
    ("语义_未知命名空间",  '设 z = 瞎编命名空间.随便什么(1);\n打印(z);\n', "compile", "语义"),
    ("语义_未知modcall",  '设 z = 数学.这个函数根本不存在(1);\n打印(z);\n', "compile", "语义"),
    ("语义_未定义变量",   '打印(从来没声明过的变量);\n',            "compile", "语义"),
    ("语义_除零常量",     '设 a = 1 / 0;\n打印(a);\n',             "compile", "语义"),
    ("语义_除零变量",     '设 k = 0;\n设 a = 1 / k;\n打印(a);\n',   "fault-diag", "运行时"),
    # 运行期
    ("运行_数组越界",     '设 arr = [1,2,3];\n打印(arr[99]);\n',    "run-fault", "运行时"),
    ("运行_负下标",       '设 arr = [1,2,3];\n打印(arr[0 - 5]);\n', "run-fault", "运行时"),
    ("运行_空解引用",     '设 p = 空;\n打印(p.字段);\n',            "run-fault", "运行时"),
    ("运行_整数除零",     '设 a = 0;\n设 b = 10 / a;\n打印(b);\n',  "run-fault", "运行时"),
    ("运行_整数取模零",   '设 a = 0;\n设 b = 10 % a;\n打印(b);\n',  "run-fault", "运行时"),
    # 正常程序（不得误报）
    ("正常_基本运算",     '设 a = 6;\n设 b = 7;\n打印("R=" + (a * b));\n', "ok", None),
    ("正常_合法modcall",  '打印("R=" + 数学.绝对值(-5));\n',        "ok", None),
    ("正常_合法字符串",   '打印("R=" + 字符串.包含("hello","ell"));\n', "ok", None),
]

ERROR_KINDS = ("语法错误", "语义错误", "链接错误", "汇编错误", "运行时错误")
TONE_RE = re.compile(r"杂鱼|警告~|欧尼酱")
LINE_RE = re.compile(r"第\s*\d+\s*行")
COL_RE = re.compile(r"第\s*\d+\s*列|列\s*\d+|\d+\s*列")
_MEM_RE = re.compile(r"^\[mem:")

AL_DEF = {
    "AL1": "编译失败必须有 stderr 诊断",
    "AL2": "运行期失败必须有 stderr 诊断",
    "AL3": "诊断含错误类型标记且类别与期望一致",
    "AL4": "编译期诊断含行号",
    "AL5": "编译期诊断含列号",
    "AL6": "语气风格一致（杂鱼~/警告~/欧尼酱）",
    "AL7": "静默错误被消灭（期望失败者必须真的失败）",
    "AL8": "合法程序不误报且无噪音",
}


# 工具
def meaningful(text):
    """去掉空行与 `[mem:` 工作集噪音后的有效行。"""
    if not text:
        return []
    return [ln for ln in text.replace("\r\n", "\n").splitlines()
            if ln.strip() and not _MEM_RE.match(ln)]


def resolve_cc():
    raw = (os.environ.get("ATL_TEST_CC") or "").strip()
    if not raw:
        return os.path.join(HERE, EXE_NAME), "默认（仓库根 AT-V2.exe）"
    p = raw if os.path.isabs(raw) else os.path.join(HERE, raw)
    return os.path.abspath(os.path.normpath(p)), "ATL_TEST_CC 覆盖"


def run_capture(argv, cwd, timeout=300):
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


def collect(scen, cc, tmp, verbose=False):
    """把一个场景真的跑一遍, 返回原始观测（不判定）。"""
    name, src, want, kw = scen
    safe = re.sub(r"[^\w]", "_", name)
    p = os.path.join(tmp, safe + ".at")
    exe = os.path.join(tmp, safe + ".exe")
    with open(p, "w", encoding="utf-8", newline="") as f:
        f.write(src)
    if os.path.exists(exe):
        os.remove(exe)
    o = {"name": name, "want": want, "kw": kw,
         "compile_rc": None, "run_rc": None, "cerr": "", "rerr": "",
         "rout": "", "has_exe": False}
    rc, _out, err = run_capture([cc, "-exe", p, "-out=" + exe], tmp, 300)
    o["compile_rc"], o["cerr"], o["has_exe"] = rc, err, os.path.exists(exe)
    if o["has_exe"]:
        rrc, rout, rerr = run_capture([exe], tmp, 120)
        o["run_rc"], o["rout"], o["rerr"] = rrc, rout, rerr
    return o


# 判定（纯函数，便于单测）
def judge(scen, o):
    """返回 (是否失败, 失败所在阶段, 有效诊断行, 各验收项结果, 失败原因)。

    只做"是否成立"的事实判定, 不做"该不该红"的聚合 —— 聚合在 aggregate()。
    """
    name, _src, want, kw = scen
    ce, re_ = meaningful(o["cerr"]), meaningful(o["rerr"])
    crc, rrc = o["compile_rc"], o["run_rc"]

    if want == "ok":
        if crc != 0:
            return False, "compile", ce, {}, ""
        if rrc != 0:
            return False, "run", re_, {}, ""
        return False, "", [], {}, ""      # 成功: 没有"失败"可言

    reason = ""
    if want == "compile":
        failed, stage = (crc != 0), "compile"
        diag = ce
        if not failed:
            reason = "静默: 应编译失败却 rc=0"
    elif want == "run-fault":
        if not o["has_exe"]:
            failed, stage, diag = (crc != 0), "compile", ce
            reason = "预期运行期失败, 但编译未产出 exe（rc=%s）" % crc
        else:
            failed, stage, diag = (rrc != 0), "run", re_
            if not failed:
                reason = "静默: 应运行期失败却 rc=0"
    elif want == "fault-diag":
        if crc != 0:
            failed, stage, diag = True, "compile", ce
        elif rrc not in (0, None):
            failed, stage, diag = True, "run", re_
        else:
            failed, stage, diag = False, "", (ce + re_)
            reason = "静默: 应失败却成功（编译 rc=0, 运行 rc=%s）" % rrc
    else:
        return False, "", [], {}, "未知期望阶段 %r" % want

    chk = {}
    if failed:
        joined = "\n".join(diag)
        if stage == "compile":
            chk["AL1"] = bool(diag)
        else:
            chk["AL2"] = bool(diag)
        chk["AL3"] = category_ok(want, stage, joined, kw)
        chk["AL6"] = bool(TONE_RE.search(joined))
        if stage == "compile":
            chk["AL4"] = bool(LINE_RE.search(joined))
            chk["AL5"] = bool(COL_RE.search(joined))
    return failed, stage, diag, chk, reason


def category_ok(want, stage, joined, kw):
    """AL3 的"类别与期望一致"判据。"""
    kinds = [k for k in ERROR_KINDS if k in joined]
    if not kinds:
        return False
    if kw is None or kw in joined:
        return True
    if want == "fault-diag" and stage == "compile" and \
            ("语义错误" in joined or "语法错误" in joined):
        return True
    return False


def aggregate(rows):
    """把逐场景结果汇总成 AL1..AL8。返回 {AL: {pass, applied, bad:[场景]}}。"""
    res = {}
    for al in AL_DEF:
        res[al] = {"pass": True, "applied": 0, "bad": []}

    for r in rows:
        want, failed, chk = r["want"], r["failed"], r["chk"]
        if want == "ok":
            # AL8: 合法程序不得被误报, 且 stderr 不得有非错误噪音
            res["AL8"]["applied"] += 1
            noise = r["err_noise"]
            if failed or noise:
                res["AL8"]["pass"] = False
                res["AL8"]["bad"].append(
                    r["name"] + ("(误报)" if failed else "(噪音:%s)" % noise[:60]))
            continue
        # 非 ok: AL7 看"是否真的失败"
        res["AL7"]["applied"] += 1
        if not failed:
            res["AL7"]["pass"] = False
            res["AL7"]["bad"].append(r["name"])
            continue
        for al, ok in chk.items():
            res[al]["applied"] += 1
            if not ok:
                res[al]["pass"] = False
                res[al]["bad"].append(r["name"])
    return res


# main
def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    if "--help" in argv or "-h" in argv:
        print(__doc__)
        return 0
    verbose = "--verbose" in argv or "-v" in argv
    json_path = None
    for i, a in enumerate(argv):
        if a == "--json" and i + 1 < len(argv):
            json_path = argv[i + 1]
        elif a.startswith("--json="):
            json_path = a.split("=", 1)[1]

    cc, cc_src = resolve_cc()
    t0 = time.time()
    if not os.path.exists(cc):
        print("!! 被测编译器不存在: %s（来源: %s）" % (cc, cc_src))
        print("   用 ATL_TEST_CC=<路径> 指定编译器，或先构建 AT-V2.exe")
        _write_json(json_path, {"ok": False, "cc": cc,
                                "env_error": "编译器不存在"})
        return 2

    tmp = tempfile.mkdtemp(prefix="atl_errtests_")
    print("=== 任务三验收: 错误可诊断性 ===")
    print("=== 被测编译器 %s（%s B）===" % (cc, format(os.path.getsize(cc), ",")))
    print("=== 编译器来源: %s ===" % cc_src)
    print("=== 临时目录: %s ===" % tmp)
    print("验收标准 AL1..AL8 见脚本头部注释")
    print()

    rows = []
    try:
        gsrc = os.path.join(tmp, "_gate.at")
        gexe = os.path.join(tmp, "_gate.exe")
        with open(gsrc, "w", encoding="utf-8", newline="") as f:
            f.write('打印("ok");\n')
        grc, _go, gerr = run_capture([cc, "-exe", gsrc, "-out=" + gexe], tmp, 300)
        if grc != 0 or not os.path.exists(gexe):
            print(">>> 被测编译器不可用（编译小程序 rc=%s）<<<" % grc)
            print("    %s" % " ".join(meaningful(gerr))[-200:])
            _write_json(json_path, {"ok": False, "cc": cc,
                                    "env_error": "编译小程序失败 rc=%s" % grc})
            return 2

        print("%-18s %-11s %-7s %-7s %s" % ("场景", "期望", "编译rc", "运行rc", "结果"))
        print("-" * 104)

        silent = []
        for scen in SCEN:
            o = collect(scen, cc, tmp, verbose)
            failed, stage, diag, chk, reason = judge(scen, o)
            noise = ""
            if scen[2] == "ok":
                noise = " ".join(meaningful(o["cerr"]) + meaningful(o["rerr"]))
            row = {"name": scen[0], "want": scen[2], "kw": scen[3],
                   "compile_rc": o["compile_rc"], "run_rc": o["run_rc"],
                   "has_exe": o["has_exe"],
                   "failed": failed, "stage": stage, "chk": chk,
                   "err_noise": noise,
                   "diag": diag[:4], "reason": reason}
            rows.append(row)

            if scen[2] == "ok":
                verdict = "PASS(无误报)" if not failed and not noise else (
                    "FAIL(合法程序被误报)" if failed else "FAIL(stderr 有噪音)")
            elif not failed:
                verdict = "FAIL(%s)" % (reason or "静默: 应失败却成功")
                silent.append((scen[0], scen[2]))
            else:
                bad = [k for k, v in chk.items() if not v]
                verdict = "PASS" if not bad else "FAIL(" + ",".join(bad) + ")"
            row["verdict"] = verdict
            print("%-18s %-11s %-7s %-7s %s"
                  % (scen[0], scen[2], o["compile_rc"],
                     o["run_rc"] if o["has_exe"] else "-", verdict))
            if verbose and diag:
                for ln in diag[:2]:
                    print("        | " + ln[:160])

        print("-" * 104)
        n = len(rows)
        nfail = sum(1 for r in rows if r["verdict"].startswith("FAIL"))
        print("总计 %d 项, PASS %d, 未通过 %d" % (n, n - nfail, nfail))

        if silent:
            print()
            print("=== 静默失败清单（应失败却成功, 需修） ===")
            for nm, w in silent:
                print("  [%s] %s" % (w, nm))

        print()
        print("=== 有诊断者: 逐条验收项 ===")
        for r in rows:
            if r["failed"] and r["chk"]:
                marks = " ".join("%s=%s" % (k, "Y" if v else "N")
                                 for k, v in r["chk"].items())
                print("  %-18s %s" % (r["name"], marks))
                if r["diag"]:
                    print("       实际: %s" % r["diag"][0][:92])

        # AL1..AL8 汇总
        als = aggregate(rows)
        print()
        print("=== AL1..AL8 门禁 ===")
        for al in sorted(als):
            v = als[al]
            if v["applied"] == 0:
                state = "N/A（本轮无适用场景）"
            else:
                state = ("%s（%d/%d 场景）"
                         % ("PASS" if v["pass"] else "FAIL",
                            v["applied"] - len(v["bad"]), v["applied"]))
            print("  %-4s %-34s %s" % (al, AL_DEF[al], state))
            if v["bad"]:
                print("        未过: %s" % ", ".join(v["bad"][:6]))

        al_fail = [al for al in sorted(als) if not als[al]["pass"]]
        ok = not al_fail and not silent
        print()
        print("===================================")
        if ok:
            print(">>> 错误可诊断性验收通过（AL1..AL8 全部满足）<<<")
        else:
            print(">>> 错误可诊断性验收失败 <<<")
            if al_fail:
                print("    未过项: %s" % ", ".join(al_fail))
            if silent:
                print("    静默场景: %d 条" % len(silent))
        elapsed = round(time.time() - t0, 1)
        print("耗时 %.1f s" % elapsed)

        _write_json(json_path, {
            "ok": ok, "cc": cc, "cc_source": cc_src, "elapsed_s": elapsed,
            "total": n, "failed": nfail,
            "silent": [nm for nm, _w in silent],
            "al": {al: {"pass": als[al]["pass"],
                        "applied": als[al]["applied"],
                        "bad": als[al]["bad"]} for al in sorted(als)},
            "scenarios": [{k: r[k] for k in
                           ("name", "want", "kw", "compile_rc", "run_rc",
                            "has_exe", "failed", "stage", "chk", "verdict")}
                          for r in rows],
        })
        return 0 if ok else 1
    finally:
        if os.environ.get("ATL_ACCEPT_KEEP") == "1":
            print("(ATL_ACCEPT_KEEP=1：保留临时目录 %s)" % tmp)
        else:
            shutil.rmtree(tmp, ignore_errors=True)


def _write_json(path, obj):
    if not path:
        return
    try:
        with open(path, "w", encoding="utf-8") as f:
            json.dump(obj, f, ensure_ascii=False, indent=1)
        print("(机器可读结果已写入 %s)" % path)
    except OSError as e:
        print("!! 写入 %s 失败: %s" % (path, e))


if __name__ == "__main__":
    sys.exit(main())
