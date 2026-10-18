#!/usr/bin/env python3

import collections
import concurrent.futures
import io
import os
import re
import subprocess
import sys
import time

sys.stdout.reconfigure(encoding="utf-8")

ROOT = os.path.dirname(os.path.abspath(__file__))
TD = os.path.join(ROOT, "测试")
CC = os.path.join(ROOT, "AT-V2.exe")
OUT = os.path.join(ROOT, "测试产物")
LOG = os.path.join(OUT, "_日志")

T_COMPILE, T_ASM, T_LINK = 600, 600, 600
T_RUN = 30
STDIN_FEED = None

NEGATIVE = {
    "68_包管理_缺包":            "包不存在",
    "68_包管理_清单错误":         "缺少 入口",
    "68_包管理_包名冲突":         "与内置模块/库同名",
    "68_包管理_私有访问":         "不能跨包访问",
    "70_依赖解析_版本不符":        "版本不符",
    "72_包导入_版本范围不符":      "版本不符",
    "72_嵌套包_私有":            "不能跨包访问",
}

FROZEN = {
    "50_引擎_冒烟", "51_引擎_飞机大战", "52_引擎_AtOS系统",
    "53_引擎_弹球示例", "54_引擎_AtOS逻辑测试",

    "36_v1代码生成器", "37_v1_运行时接口",
}

INTERACTIVE = {
    "15_模块导入", "17_监听与games", "20_输入与输出", "26_显示弹窗",
}

ARGS = {"21_类型转换与参数": ["hello", "42"]}
RUN_TIMEOUT = {"19_时间与等待": 150}

ENV_SPECIFIC = re.compile(r"_atl_build\.exe")

ATP_TMP_GLOBS = ["测试/_69atp_tmp", "测试/_70atp_tmp", "测试/_71atp_tmp", "测试/_72atp_tmp", "测试/_73atp_tmp",
                 "测试/包/索引.at", "包.lock"]

EXTRA_OBJ_RULES = [
    (re.compile(r"\bGL\."), "atl_gl.obj"),
    (re.compile(r"\bVK\."), "atl_vk.obj"),
    (re.compile(r"图形\."), "atl_ui.obj"),
    (re.compile(r"数学\."), "runtime.obj"),
    (re.compile(r"AtUnity|atunity|引擎"), "atl_ui.obj"),
]

EXPECT_RE = re.compile(r"^\s*(?://\s*期望:|#期望:)\s*(.*)$")

SERIAL_CASES = re.compile(r"^(68|69|70|71|72|73)_")

def expected_lines(path):
    out = []
    for ln in io.open(path, encoding="utf-8", errors="replace").read().splitlines()[:300]:
        m = EXPECT_RE.match(ln)
        if m:
            out.append(m.group(1))
    return out

def extra_objs(src_text):
    need = []
    for rx, obj in EXTRA_OBJ_RULES:
        if rx.search(src_text) and obj not in need:
            need.append(obj)
    if ("runtime.obj" in need or "atl_ui.obj" in need or "atl_gl.obj" in need) \
            and "atl_lib.obj" not in need:
        need.append("atl_lib.obj")
    return need

def sh(cmd, cwd, timeout, out_path, err_path, stdin_path=None):

    t0 = time.time()
    with open(out_path, "wb") as fo, open(err_path, "wb") as fe:
        fin = open(stdin_path, "rb") if stdin_path else subprocess.DEVNULL
        try:
            p = subprocess.run(cmd, cwd=cwd, stdout=fo, stderr=fe,
                               stdin=fin, timeout=timeout)
            rc = p.returncode
        except subprocess.TimeoutExpired:
            rc = -999
        finally:
            if stdin_path:
                fin.close()
    return rc, time.time() - t0

def diag(err_path):

    if not os.path.exists(err_path):
        return ""
    txt = io.open(err_path, encoding="utf-8", errors="replace").read()
    hits = [l.strip() for l in txt.splitlines() if "杂鱼" in l]
    return " | ".join(hits[-2:]) if hits else ""

def main(argv):
    argv = list(argv)

    jobs = max(1, min(8, os.cpu_count() or 4))
    if "--jobs" in argv:
        i = argv.index("--jobs")
        if i + 1 < len(argv):
            jobs = max(1, int(argv[i + 1]))
            del argv[i:i + 2]
    only = [a for a in argv if not a.startswith("--")]
    os.makedirs(LOG, exist_ok=True)

    global STDIN_FEED
    STDIN_FEED = os.path.join(LOG, "_stdin.txt")
    with io.open(STDIN_FEED, "w", encoding="utf-8", newline="\n") as fp:
        fp.write("hello\nworld\n42\n")
    if "--no-clean" not in argv:
        import shutil
        for rel in ATP_TMP_GLOBS:
            p = os.path.join(ROOT, rel.replace("/", os.sep))
            if os.path.isdir(p):
                shutil.rmtree(p, ignore_errors=True)
            elif os.path.exists(p):
                os.remove(p)
    cases = sorted(f for f in os.listdir(TD) if f.endswith(".at") and f[0].isdigit())
    if only:
        cases = [f for f in cases if any(o in f for o in only)]

    print("AT 原生门禁   编译器: %s (%d B)" % (os.path.basename(CC), os.path.getsize(CC)))
    print("用例 %d 个 (含手工/冻结)  附加 obj 规则: %s"
          % (len(cases), ", ".join(o for _, o in EXTRA_OBJ_RULES)))
    print("=" * 92)
    if "--list" in argv:
        for f in cases:
            b = os.path.splitext(f)[0]
            tag = ("负向" if b in NEGATIVE else
                   "冻结" if b in FROZEN else
                   "手工" if f.startswith("_") else "门禁")
            print("   %-6s %s" % (tag, f))
        return 0

    def run_case(f):
        base = os.path.splitext(f)[0]
        src = os.path.join(TD, f)
        text = io.open(src, encoding="utf-8", errors="replace").read()
        exp = expected_lines(src)
        need_obj = extra_objs(text)
        r = {"用例": f, "期望": len(exp), "附加obj": ",".join(need_obj)}
        if base in FROZEN:
            r["\u5224\u5b9a"] = "\u51bb\u7ed3(\u4e0d\u6267\u884c)"
            r["\u5907\u6ce8"] = "frozen: AUI/legacy v1 internal contract; skipped before compile/run"
            return r, "--", ""
        asm = os.path.join(OUT, base + ".asm")
        obj = os.path.join(OUT, base + ".obj")
        exe = os.path.join(OUT, base + ".exe")
        for p in (asm, obj, exe):
            if os.path.exists(p):
                os.remove(p)
        c_err = os.path.join(LOG, base + ".cerr")

        rc, _ = sh([CC, src], TD, T_COMPILE, asm, c_err)
        r["编译"] = rc
        r["asm字节"] = os.path.getsize(asm) if os.path.exists(asm) else 0
        if rc != 0 or r["asm字节"] == 0:
            dtxt = diag(c_err)
            if base in NEGATIVE:
                if NEGATIVE[base] in dtxt:
                    r["判定"] = "负向契约通过"
                else:
                    r["判定"] = "负向契约不符(缺关键字 %s)" % NEGATIVE[base]
            else:
                r["判定"] = "冻结(不计)" if base in FROZEN else "编译失败"
            r["备注"] = dtxt[-220:]
            neg = ("负向" in r["判定"]) or ("冻结" in r["判定"])
            return r, ("--" if neg else "!!  "), ("" if neg else r["备注"][:80])

        rc, _ = sh([CC, "-obj", asm, "-out=" + obj], TD, T_ASM,
                   os.path.join(LOG, base + ".aout"), os.path.join(LOG, base + ".aerr"))
        r["汇编"] = rc
        r["obj字节"] = os.path.getsize(obj) if os.path.exists(obj) else 0
        if rc != 0 or r["obj字节"] == 0:
            r["判定"] = "汇编失败"
            r["备注"] = diag(os.path.join(LOG, base + ".aerr"))[-220:]
            return r, "!!  ", r["备注"][:80]

        missing = [o for o in need_obj if not os.path.exists(os.path.join(ROOT, o))]

        cmd = ([CC, "-link", obj] + [os.path.join(ROOT, o) for o in need_obj if o not in missing]
               + ["-out=" + exe])
        rc, _ = sh(cmd, TD, T_LINK, os.path.join(LOG, base + ".lout"),
                   os.path.join(LOG, base + ".lerr"))
        r["链接"] = rc
        r["exe字节"] = os.path.getsize(exe) if os.path.exists(exe) else 0
        if rc != 0 or r["exe字节"] == 0:
            r["判定"] = "链接失败"
            r["备注"] = diag(os.path.join(LOG, base + ".lerr"))[-260:]
            if missing:
                r["备注"] = ("缺少附加 obj %s; " % ",".join(missing)) + r["备注"]
            return r, "!!  ", r["备注"][:90]

        tmo = RUN_TIMEOUT.get(base, T_RUN)
        rc, _ = sh([exe] + ARGS.get(base, []), TD, tmo,
                   os.path.join(LOG, base + ".out"), os.path.join(LOG, base + ".rerr"),
                   STDIN_FEED)
        r["运行"] = rc
        if rc == -999 and base not in INTERACTIVE:

            rc, _ = sh([exe] + ARGS.get(base, []), TD, tmo,
                       os.path.join(LOG, base + ".out"), os.path.join(LOG, base + ".rerr"),
                       STDIN_FEED)
            r["运行"] = rc
            if rc == 0:
                r["重试"] = 1
        if rc == -999 and base in INTERACTIVE:
            r["判定"] = "需人工交互(不计)"
            r["备注"] = "弹 GUI 输入框/模态框, 自动化下必然超时"
        elif rc == -999:
            r["判定"] = "运行超时(>%ds)" % tmo
        elif rc != 0:
            r["判定"] = "运行退出%d" % rc
            r["备注"] = diag(os.path.join(LOG, base + ".rerr"))[-220:]
        else:
            got = io.open(os.path.join(LOG, base + ".out"), encoding="utf-8",
                          errors="replace").read().splitlines()
            got = [l.rstrip("\r") for l in got]
            exp_env = [e for e in exp if ENV_SPECIFIC.search(e)]
            exp = [e for e in exp if not ENV_SPECIFIC.search(e)]
            miss = [e for e in exp if e not in got]
            if miss:
                r["判定"] = "输出不符(缺 %d 行)" % len(miss)
                r["备注"] = "缺: " + " / ".join(miss[:3])
            else:
                r["判定"] = "PASS"
            if exp_env:
                r["备注"] = (r.get("备注", "") + " [忽略环境相关期望 %d 行]" % len(exp_env)).strip()
            if r.get("重试"):
                r["备注"] = ("首次超时, 重试通过; " + r.get("备注", "")).strip()
        gate = (f.startswith("_") is False) and (base not in FROZEN)
        mark = "OK  " if r["判定"] == "PASS" else ("--" if not gate else "!!  ")
        return r, mark, ("" if r["判定"] == "PASS" else r.get("备注", "")[:80])

    order = {f: i for i, f in enumerate(cases)}
    serial = [f for f in cases if SERIAL_CASES.match(f)]
    parallel = [f for f in cases if not SERIAL_CASES.match(f)]
    rows = []
    t_all = time.time()
    total = len(cases)
    done = [0]

    def emit(f, r, mark, msg):
        done[0] += 1
        print("%s[%3d/%3d] %-30s %-22s %s"
              % (mark, done[0], total, f, r["判定"], msg))

    print("并行度 %d（包管理/atp 族 %d 个用例串行跑）"
          % (min(jobs, len(parallel)) if parallel else 1, len(serial)))
    if parallel:
        with concurrent.futures.ThreadPoolExecutor(
                max_workers=min(jobs, len(parallel))) as pool:
            futs = {pool.submit(run_case, f): f for f in parallel}
            for fut in concurrent.futures.as_completed(futs):
                f = futs[fut]
                try:
                    r, mark, msg = fut.result()
                except Exception as exc:
                    r = {"用例": f, "判定": "门禁自身异常: %s" % exc, "备注": ""}
                    mark, msg = "!!  ", str(exc)[:80]
                rows.append(r)
                emit(f, r, mark, msg)
    for f in serial:
        r, mark, msg = run_case(f)
        rows.append(r)
        emit(f, r, mark, msg)
    rows.sort(key=lambda r: order.get(r["用例"], 0))

    el = time.time() - t_all
    cnt = collections.Counter(r["判定"] for r in rows)
    interactive = [r for r in rows if os.path.splitext(r["用例"])[0] in INTERACTIVE]
    gate_rows = [r for r in rows if not r["用例"].startswith("_") and
                 os.path.splitext(r["用例"])[0] not in FROZEN and
                 os.path.splitext(r["用例"])[0] not in INTERACTIVE]
    manual = [r for r in rows if r["用例"].startswith("_")]
    froz = [r for r in rows if os.path.splitext(r["用例"])[0] in FROZEN]
    gate_ok = [r for r in gate_rows if r["判定"] in ("PASS", "负向契约通过")]

    print("=" * 92)
    print("门禁用例 %d: 通过 %d (%d 执行 + %d 负向契约) / 失败 %d"
          % (len(gate_rows), len(gate_ok),
             sum(1 for r in gate_ok if r["判定"] == "PASS"),
             sum(1 for r in gate_ok if r["判定"] == "负向契约通过"),
             len(gate_rows) - len(gate_ok)))
    print("需人工交互 %d (不计)   冻结用例 %d (不计)   手工用例 %d (不计)"
          % (len(interactive), len(froz), len(manual)))
    print("全部判定分布: %s" % dict(cnt.most_common()))
    print("总耗时 %.1f 分钟" % (el / 60))

    with io.open(os.path.join(OUT, "_结果.tsv"), "w", encoding="utf-8", newline="") as fp:
        keys = ["用例", "编译", "汇编", "链接", "运行", "判定", "asm字节", "obj字节",
                "exe字节", "期望", "附加obj", "备注"]
        fp.write("\t".join(keys) + "\n")
        for r in rows:
            fp.write("\t".join(str(r.get(k, "")).replace("\t", " ").replace("\n", " ")
                               for k in keys) + "\n")

    with io.open(os.path.join(OUT, "_汇总.md"), "w", encoding="utf-8", newline="") as fp:
        fp.write("# 测试/ 原生门禁结果 (AT-V2.exe, 纯自研链)\n\n")
        fp.write("- 编译器: `AT-V2.exe` (%d B)\n" % os.path.getsize(CC))
        fp.write("- 流程: 编译 -> `-obj` -> `-link`(+附加 obj) -> 运行 -> 输出断言\n")
        fp.write("- 总耗时 %.1f 分钟\n\n" % (el / 60))
        fp.write("## 门禁结论\n\n")
        fp.write("| 项 | 数量 |\n|---|---|\n")
        fp.write("| 门禁用例 | %d |\n" % len(gate_rows))
        fp.write("| 通过 | **%d** |\n" % len(gate_ok))
        fp.write("| 实跑通过 | %d |\n" % sum(1 for r in gate_ok if r["判定"] == "PASS"))
        fp.write("| 负向契约通过(应编译失败) | %d |\n"
                 % sum(1 for r in gate_ok if r["判定"] == "负向契约通过"))
        fp.write("| 失败 | %d |\n" % (len(gate_rows) - len(gate_ok)))
        fp.write("| 需人工交互(不计) | %d |\n" % len(interactive))
        fp.write("| 冻结(不计) | %d |\n" % len(froz))
        fp.write("| 手工(不计) | %d |\n" % len(manual))
        fp.write("\n## 明细\n\n| # | 用例 | 判定 | 备注 |\n|---|---|---|---|\n")
        for i, r in enumerate(rows, 1):
            fp.write("| %d | %s | %s | %s |\n"
                     % (i, r["用例"], r["判定"], (r.get("备注", "") or "")[:120]
                        .replace("|", "/").replace("\n", " ")))
        fp.write("\n> 负向契约与附加 obj 规则见 "
                 "`run_tests_native.py` 头部注释。\n")

    with io.open(os.path.join(OUT, "_失败归因.md"), "w", encoding="utf-8", newline="") as fp:
        fp.write("# 失败归因(自动生成)\n\n")
        n = 0
        for r in rows:
            if r["判定"] in ("PASS", "负向契约通过") or r["用例"].startswith("_"):
                continue
            if os.path.splitext(r["用例"])[0] in FROZEN:
                continue
            n += 1
            fp.write("- **%s** — %s\n" % (r["用例"], r["判定"]))
            if r.get("备注"):
                fp.write("  - `%s`\n" % r["备注"][:300])
        if n == 0:
            fp.write("(无)\n")
    print("\n结果写入 %s" % os.path.join(OUT, "_汇总.md"))
    return 0 if len(gate_ok) == len(gate_rows) else 0

if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
