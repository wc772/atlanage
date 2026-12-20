# -*- coding: utf-8 -*-
"""比较普通模式与 -pro 的编译和运行结果，分别检查用例预期。"""
import dataclasses
import glob
import os
import re
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.abspath(__file__))
CC_NAME = "AT-V2.exe"
DEFAULT_CC = os.path.join(ROOT, CC_NAME)
CC = DEFAULT_CC                       # 兼容旧 import / 单测 monkeypatch
TD = os.path.join(ROOT, "测试")
PRO = os.path.join(TD, "pro")
OUT_ROOT = os.path.join(ROOT, "temp", "pro_ab")
OUT = OUT_ROOT                        # 兼容旧 import
STDIN_TEXT = "hello\nworld\n42\n"
COMPILE_TIMEOUT = 300
DEFAULT_RUN_TIMEOUT = 30

# 全量模式额外排除（-exe 单步链覆盖不到 / 不稳定）
SKIP_PREFIX = ("68_", "69_", "70_", "71_", "72_", "73_")   # 包管理/atp 族：共享包锁与索引
SKIP_NAMES = {
    "11_网络操作", "25_综合示例_网络爬虫",                  # 输出随网络 flaky
}

# 只做最小、显式、逐用例的归一化；其余 stdout 仍逐字节比较。
NORMALIZE = {
    "27_位运算与字节": [
        (re.compile(r"分配地址 = \d+"), "分配地址 = <addr>"),
    ],
    "13_内存操作": [
        (re.compile(r"0x[0-9A-Fa-f]+"), "0x<addr>"),
        (re.compile(r"<内存:\d+>"), "<内存:<addr>>"),
    ],
    "19_时间与等待": [
        (re.compile(r"\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}"), "<datetime>"),
        (re.compile(r"耗时=\d+ms"), "耗时=<ms>"),
    ],
    "43_性能基准": [
        (re.compile(r"耗时=\d+ms"), "耗时=<ms>"),
        (re.compile(r"总计耗时=\d+ms"), "总计耗时=<ms>"),
    ],
    "24_综合示例_系统编程": [
        (re.compile(r"0x<内存:\d+>"), "0x<内存:<addr>>"),
        (re.compile(r"0x[0-9A-Fa-f]+"), "0x<addr>"),
    ],
    "90_我的世界_核心逻辑": [
        (re.compile(r"耗时(?:\(ms\))?=\d+"), "耗时=<ms>"),
    ],
}

# 测试/pro 夹具没有写 // 期望: 行
PRO_EXPECTED = {
    "p1_常量折叠": ("a=14", "b=73", "c=abcdef", "真分支", "计数=5"),
    "p2_空函数": ("p2-开始", "p2-结束"),
    "p3_对象清理": ("p3-开始", "u=7", "p3-结束"),
    "p4_护栏": ("x=6", "i=0", "i=1", "i=2", "值=42", "副作用",
                "副作用返回=9", "g=11", "构造执行"),
    "p5_常量分支": ("p5-F", "p5-T", "p5-CMP-F", "p5-CMP-T",
                    "p5-FN-F", "p5-FN-T"),
    "p6_又如果链": ("中", "高", "低", "p6-中"),
    "p7_递增写检测": ("i1=1", "i3=3", "i2=2", "sum=45",
                      "j=0", "j=1", "j=2"),
    "p8_位运算字节": ("and=15", "or=255", "xor=240", "not=-256",
                      "shl=4080", "shr=15", "b0=72", "b1=101",
                      "b2=108", "b3=108", "b4=111", "m=65"),
    "p9_引子赋值": ("a=3", "s=HelloWorld", "b=30", "c=7"),
    "p10_默认参数": ("你好小王", "早上好小王", "总和=15"),
}

# 默认值；能 import run_tests_native 时以它为唯一事实来源。
NEGATIVE, FROZEN, INTERACTIVE = set(), set(), set()
ARGS, RUN_TIMEOUT = {}, {}
_extra_objs = None
RTN = None
try:
    import run_tests_native as RTN
except Exception as exc:
    print("[warn] 无法 import run_tests_native: %r（全量模式不做分类过滤）" % (exc,),
          file=sys.stderr)
else:
    NEGATIVE = set(getattr(RTN, "NEGATIVE", ()))
    FROZEN = set(getattr(RTN, "FROZEN", ()))
    INTERACTIVE = set(getattr(RTN, "INTERACTIVE", ()))
    ARGS = {k: list(v) for k, v in getattr(RTN, "ARGS", {}).items()}
    RUN_TIMEOUT = dict(getattr(RTN, "RUN_TIMEOUT", {}))
    _extra_objs = getattr(RTN, "extra_objs", None)

EXPECT_RE = re.compile(r"^\s*(?://\s*期望:|#期望:)\s*(.*)$")
EXPECT_SCAN_LINES = 300
PASS_VERDICTS = frozenset(("PASS", "PASS(仅退出码)", "负向契约通过"))


class GateConfigError(RuntimeError):
    """配置错误，退出码为 2。"""


@dataclasses.dataclass
class GateContext:
    """保存测试配置和执行器。"""
    cc: str
    root: str
    run_dir: str
    stdin_path: object = None
    runner: object = None
    legacy_runner: bool = False

    def call(self, cmd, cwd, timeout, stdin_path=None):
        fn = self.runner or run
        if self.legacy_runner:
            if fn is _ORIGINAL_RUN:
                # 真实 run 仍用 cwd，保证旧签名调用也隔离 _b7_exe_tmp.obj
                return fn(cmd, cwd, timeout, stdin_path)
            # 旧签名 fake: run(cmd, timeout=60, stdin_path=None)
            return fn(cmd, timeout, stdin_path)
        return fn(cmd, cwd, timeout, stdin_path)


@dataclasses.dataclass
class Options:
    all: bool = False
    listing: bool = False
    help: bool = False
    cc: object = None
    positionals: list = dataclasses.field(default_factory=list)


# 路径 / 运行目录 / 编译器

def resolve_compiler(root=ROOT, env=None, explicit=None):
    """--cc > ATL_TEST_CC > <root>/AT-V2.exe；相对路径按仓库根解析。"""
    root = os.path.abspath(root or ROOT)
    env = os.environ if env is None else env
    if RTN is not None and hasattr(RTN, "resolve_compiler"):
        try:
            path = RTN.resolve_compiler(root, env, explicit)
        except Exception as exc:
            raise GateConfigError(str(exc))
    else:
        raw = explicit if explicit else env.get("ATL_TEST_CC", "")
        raw = (raw or "").strip() if isinstance(raw, str) else raw
        if not raw:
            raw = os.path.join(root, CC_NAME)
        path = os.path.abspath(raw if os.path.isabs(raw) else os.path.join(root, raw))
    path = os.path.abspath(path)
    if not os.path.isfile(path):
        raise GateConfigError(
            "编译器不存在: %s（用 --cc 或环境变量 ATL_TEST_CC 指定）" % path)
    try:
        size = os.path.getsize(path)
    except OSError as exc:
        raise GateConfigError("无法读取编译器 %s: %s" % (path, exc))
    if size <= 0:
        raise GateConfigError("编译器为空/残缺: %s (0 B)" % path)
    return path


def make_run_dir(out_root=None, run_id=None):
    """为当前进程创建独立目录，返回绝对路径。"""
    out_root = os.path.abspath(out_root or OUT_ROOT)
    os.makedirs(out_root, exist_ok=True)
    if RTN is not None and hasattr(RTN, "make_run_dir"):
        return os.path.abspath(RTN.make_run_dir(out_root, run_id=run_id))
    return os.path.abspath(tempfile.mkdtemp(prefix="run_", dir=out_root))


def prepare_stdin(run_dir=None):
    run_dir = os.path.abspath(run_dir or OUT_ROOT)
    os.makedirs(run_dir, exist_ok=True)
    path = os.path.join(run_dir, "_stdin.txt")
    with open(path, "w", encoding="utf-8", newline="\n") as fp:
        fp.write(STDIN_TEXT)
    return path


def _safe_case_name(base):
    name = re.sub(r'[\\/:*?"<>|\s]+', "_", base).strip("._")
    return (name or "case")[:80]


def _resolve_fixture(raw):
    path = raw if os.path.isabs(raw) else os.path.join(ROOT, raw)
    path = os.path.abspath(os.path.normpath(path))
    if not os.path.exists(path):
        raise GateConfigError("夹具不存在: %s" % path)
    if not os.path.isfile(path):
        raise GateConfigError("夹具不是文件: %s" % path)
    return path


# 子进程 / 编译 / 运行

def run(cmd, cwd=None, timeout=60, stdin_path=None):
    """返回 (rc, stdout_bytes, err)；超时 err='timeout'，启动失败 err='oserror:...'。"""
    if isinstance(cwd, (int, float)):
        # 旧签名 run(cmd, timeout[, stdin_path])：第二参数是数字
        if stdin_path is None and not isinstance(timeout, (int, float)):
            stdin_path = timeout
        timeout, cwd = cwd, ROOT
    cwd = os.path.abspath(cwd or ROOT)
    fin = None
    try:
        if stdin_path and os.path.exists(stdin_path):
            fin = open(stdin_path, "rb")
        p = subprocess.run(list(cmd), cwd=cwd, stdout=subprocess.PIPE,
                           stderr=subprocess.STDOUT,
                           stdin=fin or subprocess.DEVNULL,
                           timeout=timeout)
        return p.returncode, p.stdout, None
    except subprocess.TimeoutExpired:
        return None, b"", "timeout"
    except OSError as exc:
        return None, b"", "oserror:%s" % exc
    finally:
        if fin:
            fin.close()


_ORIGINAL_RUN = run


def compile_fixture(ctx, at_path=None, out_path=None, cwd=None, extra=None):
    """编译一个夹具；兼容旧签名 compile_fixture(at_path, out_path, extra=None)。"""
    if isinstance(ctx, GateContext):
        target_ctx = ctx
    else:
        legacy_at, legacy_out = ctx, at_path
        legacy_extra = None
        if isinstance(out_path, (list, tuple)):
            legacy_extra = out_path
        elif isinstance(cwd, (list, tuple)):
            legacy_extra = cwd
        else:
            legacy_extra = extra
        case_dir = os.path.dirname(os.path.abspath(legacy_out)) or ROOT
        target_ctx = GateContext(cc=CC, root=ROOT, run_dir=case_dir,
                                 legacy_runner=True)
        at_path, out_path, cwd, extra = legacy_at, legacy_out, case_dir, legacy_extra
    cmd = [target_ctx.cc, "-exe", os.path.abspath(at_path),
           "-out=" + os.path.abspath(out_path)]
    if extra:
        cmd += list(extra)
    return target_ctx.call(cmd, cwd, COMPILE_TIMEOUT, None)


def _artifact_ok(path):
    try:
        return os.path.isfile(path) and os.path.getsize(path) > 0
    except OSError:
        return False


def _diag(text, limit=300):
    lines = [line.strip() for line in (text or "").splitlines() if line.strip()]
    if not lines:
        return ""
    hits = [line for line in lines
            if ("杂鱼" in line or "错误" in line or "error" in line.lower())]
    return " | ".join((hits or lines)[-2:])[:limit]


def _is_crash(rc):
    if RTN is not None and hasattr(RTN, "is_crash"):
        return bool(RTN.is_crash(rc))
    if rc is None:
        return False
    if rc < 0:
        return True
    return (rc & 0xFFFFFFFF) >= 0x80000000


def _format_rc(rc):
    if rc is None:
        return "timeout"
    if _is_crash(rc):
        if RTN is not None and hasattr(RTN, "format_exit_code"):
            return "crash(%s)" % RTN.format_exit_code(rc)
        return "crash(0x%08X)" % (rc & 0xFFFFFFFF)
    return str(rc)


def _decode(data):
    return (data or b"").decode("utf-8", "replace") if isinstance(data, (bytes, bytearray)) \
        else (data or "")


# 归一化 / 独立期望断言

def path_replacements(ctx, np_exe, pro_exe):
    """把两侧产物路径/dir 替换成稳定占位符（换 run 目录不再造成假红）。"""
    case_dir = os.path.dirname(os.path.abspath(np_exe))
    tokens = [
        (np_exe, "<bin>"),
        (pro_exe, "<bin>"),
        (os.path.basename(np_exe), "<bin>"),
        (os.path.basename(pro_exe), "<bin>"),
        (case_dir, "<case>"),
        (ctx.run_dir, "<run>"),
    ]
    out = []
    seen = set()
    for token, repl in tokens:
        if not token:
            continue
        for form in (token, token.replace("\\", "/")):
            key = os.path.normcase(form)
            if not form or key in seen:
                continue
            seen.add(key)
            out.append((re.escape(form), repl))
    out.sort(key=lambda item: len(item[0]), reverse=True)
    return out


def normalize_text(base, data, replacements=()):
    text = _decode(data)
    for pattern, repl in replacements:
        text = re.sub(pattern, lambda m, r=repl: r, text,
                      flags=re.IGNORECASE if os.name == "nt" else 0)
    for rx, repl in NORMALIZE.get(base, []):
        text = rx.sub(lambda m, r=repl: r, text)
    return text


def expected_lines(at_path):
    """读取源文件中的期望输出。解析失败时返回空列表。"""
    if RTN is not None and hasattr(RTN, "expected_lines"):
        try:
            return list(RTN.expected_lines(at_path))
        except OSError:
            return []
    try:
        with open(at_path, encoding="utf-8", errors="replace") as fp:
            lines = fp.read().splitlines()[:EXPECT_SCAN_LINES]
    except OSError:
        return []
    out = []
    for line in lines:
        match = EXPECT_RE.match(line)
        if match:
            out.append(match.group(1))
    return out


def judge_output(expected, actual_lines):
    """独立断言一侧的 stdout；返回 (ok, verdict, note)。

    没有 `// 期望:` 声明的兼容行为与 run_tests_native 一致：按退出码通过
    （PASS_EXIT_ONLY）。只要声明了期望，就必须逐条命中（partial 模式）。
    """
    if RTN is not None and hasattr(RTN, "judge_output"):
        judgement = RTN.judge_output(expected, list(actual_lines),
                                     getattr(RTN, "MODE_PARTIAL", "partial"))
        return (judgement.verdict in PASS_VERDICTS, judgement.verdict,
                judgement.note)
    if not expected:
        return True, "PASS(仅退出码)", "用例无期望行"
    actual = list(actual_lines)
    missing = []
    for line in expected:
        if line not in actual:
            missing.append(line)
        else:
            actual.remove(line)
    if missing:
        return False, "缺少期望行", " / ".join(missing[:5])
    return True, "PASS", ""


# 单用例 A/B

def compare_one(ctx, at_path=None, base=None, case_dir=None):
    """单用例 A/B。返回 (status, detail)。status ∈ PASS/FAIL。

    新签名 compare_one(ctx, at_path, base, case_dir)；
    兼容旧签名 compare_one(at_path, base, out_dir, stdin_path)。
    """
    if not isinstance(ctx, GateContext):
        legacy_at, legacy_base = ctx, at_path
        out_dir, stdin_path = base, case_dir
        run_dir = os.path.dirname(os.path.abspath(out_dir)) or ROOT
        ctx = GateContext(cc=CC, root=ROOT, run_dir=run_dir,
                          stdin_path=stdin_path, legacy_runner=True)
        at_path, base, case_dir = legacy_at, legacy_base, out_dir
    try:
        os.makedirs(case_dir, exist_ok=True)
    except OSError as exc:
        return "FAIL", "无法创建用例目录 %s: %s" % (case_dir, exc)

    np_exe = os.path.abspath(os.path.join(case_dir, base + "_np.exe"))
    pro_exe = os.path.abspath(os.path.join(case_dir, base + "_pro.exe"))
    for stale in (np_exe, pro_exe):
        try:
            if os.path.exists(stale):
                os.remove(stale)
        except OSError as exc:
            return "FAIL", "无法清理旧产物 %s: %s" % (stale, exc)

    rc1, out1, err1 = compile_fixture(ctx, at_path, np_exe, case_dir)
    rc2, out2, err2 = compile_fixture(ctx, at_path, pro_exe, case_dir, ["-pro"])
    if err1 or err2:
        phase = "超时" if "timeout" in (err1, err2) else "异常"
        return "FAIL", "编译%s np=%s pro=%s" % (
            phase, err1 or "ok", err2 or "ok")
    if rc1 != 0 or rc2 != 0:
        return "FAIL", "编译失败 np_rc=%s pro_rc=%s np=%s pro=%s" % (
            rc1, rc2, _diag(_decode(out1)), _diag(_decode(out2)))
    for label, exe in (("np", np_exe), ("pro", pro_exe)):
        if not _artifact_ok(exe):
            return "FAIL", "%s 未产物(缺失或 0 B): %s" % (label, exe)

    args = [str(value) for value in ARGS.get(base, ())]
    timeout = RUN_TIMEOUT.get(base, DEFAULT_RUN_TIMEOUT)
    r1, o1, e1 = ctx.call([np_exe] + args, case_dir, timeout, ctx.stdin_path)
    r2, o2, e2 = ctx.call([pro_exe] + args, case_dir, timeout, ctx.stdin_path)
    if e1 or e2:
        phase = "超时" if "timeout" in (e1, e2) else "异常"
        return "FAIL", "运行%s np=%s pro=%s" % (phase, e1 or "ok", e2 or "ok")
    if _is_crash(r1) or _is_crash(r2):
        return "FAIL", "运行崩溃 np=%s pro=%s" % (_format_rc(r1), _format_rc(r2))
    if r1 != 0 or r2 != 0:
        return "FAIL", "运行退出非零 np=%s pro=%s np_out=%s pro_out=%s" % (
            _format_rc(r1), _format_rc(r2),
            _diag(_decode(o1)), _diag(_decode(o2)))

    text1, text2 = _decode(o1), _decode(o2)
    expected = expected_lines(at_path)
    if not expected and os.path.dirname(os.path.abspath(at_path)) == PRO:
        expected = list(PRO_EXPECTED.get(base, ()))
    ok1, verdict1, note1 = judge_output(expected, text1.splitlines())
    ok2, verdict2, note2 = judge_output(expected, text2.splitlines())
    if not ok1 or not ok2:
        return "FAIL", "独立期望不符 np=%s(%s) pro=%s(%s)" % (
            verdict1, note1, verdict2, note2)

    replacements = path_replacements(ctx, np_exe, pro_exe)
    norm1 = normalize_text(base, text1, replacements)
    norm2 = normalize_text(base, text2, replacements)
    if r1 != r2 or norm1 != norm2:
        return "FAIL", "stdout/rc 不一致 rc=%s/%s stdout=%dB/%dB" % (
            r1, r2, len(o1), len(o2))
    return "PASS", ""


# 冲突用例

CONFLICT_FLAGS = ("-Flash=1", "-nofastfn", "-fastotc")
CONFLICT_MARK = "-pro 不能与"


def run_conflict(ctx):
    """-pro 与互斥挡位同给必须 rc=1、无产物、有冲突提示。"""
    probe_dir = os.path.abspath(os.path.join(ctx.run_dir, "_conflict"))
    try:
        os.makedirs(probe_dir, exist_ok=True)
        src = os.path.join(probe_dir, "probe.at")
        with open(src, "w", encoding="utf-8", newline="\n") as fp:
            fp.write('打印(1);\n')
    except OSError as exc:
        return "FAIL", "无法创建冲突探针: %s" % exc

    for label, extra, exe_name in (
            ("np", [], "probe_np.exe"),
            ("pro", ["-pro"], "probe_pro.exe")):
        out = os.path.abspath(os.path.join(probe_dir, exe_name))
        rc, output, err = compile_fixture(ctx, src, out, probe_dir, extra)
        if err:
            phase = "超时" if "timeout" in err else "异常"
            return "FAIL", "冲突探针 %s 编译%s: %s" % (label, phase, err)
        if rc != 0:
            return "FAIL", "冲突探针 %s 编译失败 rc=%s %s" % (
                label, rc, _diag(_decode(output)))
        if not _artifact_ok(out):
            return "FAIL", "冲突探针 %s 未产物" % label

    for index, flag in enumerate(CONFLICT_FLAGS):
        out = os.path.abspath(os.path.join(probe_dir, "conflict_%d.exe" % index))
        try:
            if os.path.exists(out):
                os.remove(out)
        except OSError as exc:
            return "FAIL", "无法清理冲突产物 %s: %s" % (out, exc)
        rc, output, err = compile_fixture(
            ctx, src, out, probe_dir, ["-pro", flag])
        text = _decode(output)
        if err:
            phase = "超时" if "timeout" in err else "异常"
            return "FAIL", "冲突用例 %s %s: %s" % (flag, phase, err)
        if rc != 1:
            return "FAIL", "冲突用例 %s rc=%s（期望 1）%s" % (
                flag, _format_rc(rc), _diag(text))
        if _artifact_ok(out):
            return "FAIL", "冲突用例 %s 不应产物: %s" % (flag, out)
        if CONFLICT_MARK not in text:
            return "FAIL", "冲突用例 %s 缺少提示 %r: %s" % (
                flag, CONFLICT_MARK, _diag(text))
    return "PASS", ""


# 用例选择

def default_fixtures():
    return sorted(glob.glob(os.path.join(PRO, "*.at")))


def full_cases():
    cases = []
    for path in sorted(glob.glob(os.path.join(TD, "*.at"))):
        base = os.path.splitext(os.path.basename(path))[0]
        if base.startswith("_"):
            continue
        if base in NEGATIVE or base in FROZEN or base in INTERACTIVE:
            continue
        if base.startswith(SKIP_PREFIX) or base in SKIP_NAMES:
            continue
        try:
            with open(path, encoding="utf-8", errors="replace") as fp:
                text = fp.read()
        except OSError:
            continue
        if _extra_objs is not None:
            try:
                if _extra_objs(text):
                    continue
            except Exception:
                pass
        cases.append((path, base))
    return cases


def select_fixtures(raw_paths):
    cases = []
    for raw in raw_paths:
        path = _resolve_fixture(raw)
        cases.append((path, os.path.splitext(os.path.basename(path))[0]))
    return cases


def _unique_cases(cases):
    seen = set()
    out = []
    for path, base in cases:
        key = os.path.normcase(os.path.abspath(path))
        if key in seen:
            continue
        seen.add(key)
        out.append((path, base))
    return out


# CLI

USAGE = """用法:
  python _r_pro_ab.py [--cc PATH] [夹具.at ...]
  python _r_pro_ab.py --all [--cc PATH]
  python _r_pro_ab.py --list [夹具.at ...]

  --cc PATH     被测编译器（绝对路径或相对仓库根）；默认 AT-V2.exe
  --all         跑全量 测试/*.at（排除交互/冻结/负向/包管理/网络/附加 obj）
  --list        只列出选择结果，不编译
  -h, --help    显示本帮助

环境变量:
  ATL_TEST_CC   被测编译器路径；--cc 优先。相对路径按仓库根解析。

退出码: 0=全绿 1=门禁失败 2=配置/选择错误
"""


def parse_args(argv):
    opts = Options()
    index = 0
    while index < len(argv):
        arg = argv[index]
        if arg in ("-h", "--help"):
            opts.help = True
        elif arg == "--all":
            opts.all = True
        elif arg == "--list":
            opts.listing = True
        elif arg == "--cc":
            index += 1
            if index >= len(argv) or argv[index] in ("--all", "--list", "--help", "-h"):
                raise GateConfigError("--cc 需要一个编译器路径")
            opts.cc = argv[index]
        elif arg.startswith("--cc="):
            value = arg[len("--cc="):]
            if not value:
                raise GateConfigError("--cc 需要一个编译器路径")
            opts.cc = value
        elif arg == "--":
            opts.positionals.extend(argv[index + 1:])
            break
        elif arg.startswith("-"):
            raise GateConfigError("未知参数: %s" % arg)
        else:
            opts.positionals.append(arg)
        index += 1
    if opts.all and opts.positionals:
        raise GateConfigError("--all 不能与指定夹具同时使用")
    return opts


def _print_result(path, base, status, detail, full=False):
    name = (base if full else os.path.basename(path)) or base
    print("%-40s A/B %s  %s" % (name, status, detail))


def main(argv=None):
    argv = sys.argv[1:] if argv is None else list(argv)
    try:
        opts = parse_args(argv)
    except GateConfigError as exc:
        print("[config] %s" % exc, file=sys.stderr)
        return 2

    if opts.help:
        print(USAGE, end="")
        return 0

    # 先做选择：空选择必须报错
    try:
        if opts.listing:
            if opts.positionals:
                cases = select_fixtures(opts.positionals)
            else:
                cases = _unique_cases(full_cases())
            if not cases:
                print("no cases")
                print("[config] 无可列出的用例（选择为空）", file=sys.stderr)
                return 2
            for _path, base in cases:
                print(base)
            print("全文用例: %d 个" % len(cases))
            return 0

        if opts.all:
            cases = _unique_cases(full_cases())
            if not cases:
                print("no cases")
                print("[config] 无可运行的全量用例（选择为空）", file=sys.stderr)
                return 2
        else:
            raw_fixtures = opts.positionals or default_fixtures()
            if not raw_fixtures:
                print("no fixtures")
                print("[config] 无可运行的夹具（测试/pro 为空）", file=sys.stderr)
                return 2
            cases = _unique_cases(select_fixtures(raw_fixtures))
            if not cases:
                print("no cases")
                print("[config] 无可运行的夹具（选择为空）", file=sys.stderr)
                return 2

        cc = resolve_compiler(ROOT, os.environ, opts.cc)
    except GateConfigError as exc:
        print("[config] %s" % exc, file=sys.stderr)
        return 2

    try:
        run_dir = make_run_dir(OUT_ROOT)
        stdin_path = prepare_stdin(run_dir)
    except Exception as exc:
        print("[config] 无法创建运行目录: %s" % exc, file=sys.stderr)
        return 2

    ctx = GateContext(cc=cc, root=ROOT, run_dir=run_dir,
                      stdin_path=stdin_path)
    print("编译器: %s" % cc)
    print("运行目录: %s" % run_dir)

    if opts.all:
        print("全量 -pro A/B：%d 个用例（排除交互/冻结/负向/包管理/网络/附加 obj）"
              % len(cases))
        print("=" * 96)

    failures = []
    for index, (path, base) in enumerate(cases):
        case_dir = os.path.join(
            run_dir, "%03d_%s" % (index + 1, _safe_case_name(base)))
        status, detail = compare_one(ctx, path, base, case_dir)
        _print_result(path, base, status, detail, full=opts.all)
        if status == "FAIL":
            failures.append((path, detail))

    conflict_status, conflict_detail = run_conflict(ctx)
    conflict_failed = conflict_status != "PASS"
    if not conflict_failed:
        print("conflict case OK (rc=1)")
    else:
        failures.append((os.path.join(OUT_ROOT, "<conflict>"),
                         conflict_detail))
        print("conflict case FAIL  %s" % conflict_detail)

    if opts.all:
        print("=" * 96)
        case_failed = len(failures) - (1 if conflict_failed else 0)
        print("PASS=%d FAIL=%d SKIP=0" % (max(0, len(cases) - case_failed),
                                         len(failures)))

    print("=" * 64)
    if failures:
        print("FAIL: %d" % len(failures))
        for path, why in failures:
            print("   ", path, why)
        return 1
    if opts.all:
        print("全量 A/B 一致")
    else:
        print("全部 A/B 一致: %d 个夹具" % len(cases))
    return 0


if __name__ == "__main__":
    sys.exit(main())
