#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""使用 AT-V2 编译和运行原生测试，按预期输出、退出码及用例断言判定结果。"""
import argparse
import atexit
import collections
import concurrent.futures
import dataclasses
import io
import json
import os
import re
import shutil
import stat
import subprocess
import sys
import time

try:
    sys.stdout.reconfigure(encoding="utf-8")
except Exception:
    pass

ROOT = os.path.dirname(os.path.abspath(__file__))
TD = os.path.join(ROOT, "测试")
DEFAULT_CC_NAME = "AT-V2.exe"
DEFAULT_CC = os.path.join(ROOT, DEFAULT_CC_NAME)
CC = DEFAULT_CC                        # 兼容旧 import; main() 以 resolve_compiler() 为准
OUT = os.path.join(ROOT, "_T2")        # 兼容旧 import; 实际输出见 resolve_output_root()
LOG = os.path.join(OUT, "_日志")

DEFAULT_OUT_REL = os.path.join("_T2", "_native_gate")
RUN_MARKER = ".native_gate_run.json"

T_COMPILE, T_ASM, T_LINK = 600, 600, 600
T_RUN = 30                             # 默认运行上限(秒)
TIMEOUT_CODE = -999
STDIN_FEED = None                      # 兼容旧 import; main() 会初始化

# 负向契约: 用例名 -> 编译失败时 stderr 必须含的关键字(源: run_tests_atv1.ps1)
NEGATIVE = {
    "68_包管理_缺包":            "包不存在",
    "68_包管理_清单错误":         "缺少 入口",
    "68_包管理_包名冲突":         "与内置模块/库同名",
    "68_包管理_私有访问":         "不能跨包访问",
    "70_依赖解析_版本不符":        "版本不符",
    "72_包导入_版本范围不符":      "版本不符",
    "72_嵌套包_私有":            "不能跨包访问",
}

# AUI 冻结名单
# 清理：AUI V1/V2 残留用例已真实移出 测试/，不再靠"冻结名单"装门面。
FROZEN = set()

# 需人工交互(弹 GUI 输入框/模态框, 自动化下必然等到超时)
INTERACTIVE = {
    "15_模块导入", "17_监听与games", "20_输入与输出", "26_显示弹窗",
}

ARGS = {"21_类型转换与参数": ["hello", "42"]}
RUN_TIMEOUT = {"19_时间与等待": 150}       # 用例内等待合计约 69 秒

# 系统编译器测试使用 _atl_build.exe 作为产物名。
ENV_SPECIFIC = re.compile(r"_atl_build\.exe")

# 只读包用例(68_包管理 / 72_嵌套包 / 72_包导入_* )也不隔离。
ATP_TMP_GLOBS = ["_69atp_tmp", "_70atp_tmp", "_71atp_tmp", "_72atp_tmp", "_73atp_tmp",
                 "测试/包/索引.at", "包.lock"]

REPO_TEMP_WRITES = {
    # 用例名(去 .at) -> 该用例运行期会写的仓库内路径
    "69_atp工具":    ("_69atp_tmp", "测试/包/索引.at"),
    "70_依赖解析":   ("_70atp_tmp", "测试/包/索引.at"),
    "71_包工具扩展": ("_71atp_tmp", "测试/包/索引.at"),
    "72_依赖范围":   ("_72atp_tmp",),
    "72_更新":       ("_72atp_tmp",),
    "73_zip与发布":  ("_73atp_tmp",),
}

# 附加 obj: 源码特征 -> 需要的 obj
EXTRA_OBJ_RULES = [
    (re.compile(r"AUI3|__a3_|atl_a3_"), "atl_aui3.obj"),
    (re.compile(r"\bGL\."), "atl_gl.obj"),
    (re.compile(r"\bVK\."), "atl_vk.obj"),
    (re.compile(r"图形\."), "atl_ui.obj"),
    (re.compile(r"数学\."), "runtime.obj"),
    (re.compile(r"AtUnity|atunity|引擎"), "atl_ui.obj"),
]

EXPECT_RE = re.compile(r"^\s*(?://\s*期望:|#期望:)\s*(.*)$")
EXPECT_SCAN_LINES = 300

# 自校验判错(打出 FAIL) 仍会被记成"PASS(仅退出码)"弱通过 —— 等于没断言。
SELF_CHECK = {
    "55_逻辑运算符中文": {
        "ok": ("OK1", "OK2", "OK3", "OK4", "OK5", "OK6", "OK7", "OK8",
               "OK9", "OK10", "OK11"),
        "forbidden": ("FAIL",),
    },
    "57_字符串插值": {
        "ok": ("OK1", "OK2", "OK3", "OK4", "OK5", "OK6", "OK7", "OK8",
               "OK9", "OK10", "OK11"),
        "forbidden": ("FAIL",),
    },
    "58_结果类型": {
        "ok": ("OK1", "OK2", "OK3", "OK4", "OK5", "OK6", "OK7", "OK8",
               "OK9", "OK10", "OK11", "OK12"),
        "forbidden": ("FAIL",),
    },
    "59_模式匹配": {
        "ok": ("OK1", "OK2", "OK3", "OK4", "OK5", "OK6", "OK7", "OK8",
               "OK9", "OK10", "OK11"),
        "forbidden": ("FAIL",),
    },
    "60_运算符重载": {
        "ok": ("OK1", "OK2", "OK3", "OK4", "OK5", "OK6", "OK7", "OK8",
               "OK9", "OK10", "OK11", "OK12", "OK13"),
        "forbidden": ("FAIL",),
    },
    "61_泛型": {
        "ok": ("OK1", "OK2", "OK3", "OK4", "OK5", "OK6", "OK7", "OK8"),
        "forbidden": ("FAIL",),
    },
    "62_联合类型": {
        "ok": ("OK1", "OK2", "OK3", "OK4", "OK5", "OK6", "OK7", "OK8"),
        "forbidden": ("FAIL",),
    },
    "63_并发": {
        "ok": ("OK1", "OK2", "OK3", "OK4", "OK5"),
        "forbidden": ("FAIL",),
    },
    "64_通道": {
        "ok": ("OK1", "OK2", "OK3", "OK4"),
        "forbidden": ("FAIL",),
    },
    # `打印("S*: 字面量")` 明确给出; 均为字面量, 无动态值。
    "66_中文符号": {
        "lines": (
            "S1: 值",
            "S2: 3",
            "S3: 你好，世界",
            'S4: 他说"hello"',
            "S5: 名字：玄铁",
            "S6: 20",
            "S7: 引号”内",
            "S8: 全角情况",
            "S9: ab",
            "S10: 全角括号",
            "S10b: 10",
            "S11: 42",
            "S11b: 3",
            "S12: 99",
            "S13: 18",
            "S14: 12",
            "S15: 全角花括号",
        ),
        "forbidden": ("FAIL",),
    },
}

SERIAL_CASES = re.compile(r"^(68|69|70|71|72|73)_")

# 判定名(报告/TSV/退出码共用同一套字符串)
PASS = "PASS"
PASS_EXIT_ONLY = "PASS(仅退出码)"
NEG_PASS = "负向契约通过"
NEED_MANUAL = "需人工交互(不计)"
SKIP_MANUAL = "跳过(手工)"
FROZEN_SKIP = "冻结(不执行)"

PASS_VERDICTS = frozenset((PASS, PASS_EXIT_ONLY, NEG_PASS))

MODE_PARTIAL = "partial"
MODE_STRICT = "strict"
MODE_EXACT = "exact"
MODES = (MODE_PARTIAL, MODE_STRICT, MODE_EXACT)


class GateConfigError(RuntimeError):
    """配置错误，退出码为 2。"""


# 通用小工具

def case_base(filename):
    return os.path.splitext(os.path.basename(filename))[0]


def is_gate_case(filename):
    """统计自动用例，排除手工、冻结和交互用例。"""
    base = case_base(filename)
    return (not os.path.basename(filename).startswith("_")) \
        and base not in FROZEN and base not in INTERACTIVE


def repo_temp_paths_for(cases):
    """按用例名列出临时路径，按首次出现的顺序去重。"""
    out = []
    for f in cases:
        if os.path.basename(f).startswith("_"):
            continue
        base = case_base(f)
        if base in FROZEN or base in NEGATIVE:
            continue
        for rel in REPO_TEMP_WRITES.get(base, ()):
            if rel not in out:
                out.append(rel)
    return out


def compute_exit_code(rows):
    """所有计分用例通过时返回 0，有失败时返回 1。"""
    for r in rows:
        if is_gate_case(r.get("用例", "")) and r.get("判定") not in PASS_VERDICTS:
            return 1
    return 0


def is_crash(returncode):
    """Windows NTSTATUS(>=0x80000000) / POSIX 负信号 → 崩溃。"""
    if returncode is None or returncode == TIMEOUT_CODE:
        return False
    if returncode < 0:
        return True
    return (returncode & 0xFFFFFFFF) >= 0x80000000


def format_exit_code(returncode):
    return "0x%08X" % (returncode & 0xFFFFFFFF)


def step_failure(step, returncode, size, timeout=None):
    """编译/汇编/链接步骤失败原因; 成功返回 ""。

    区分"崩溃 / 超时 / 非零退出 / 零产物", 避免把崩溃伪装成普通失败。
    timeout: 该步骤实际使用的超时秒数(不传则用 T_COMPILE, 兼容旧调用)。
    """
    if returncode == TIMEOUT_CODE:
        return "%s超时(>%ds)" % (step, T_COMPILE if timeout is None else timeout)
    if is_crash(returncode):
        return "%s崩溃(%s)" % (step, format_exit_code(returncode))
    if returncode != 0:
        return "%s失败(退出%d)" % (step, returncode)
    if size == 0:
        return "%s无产物(0 B)" % step
    return ""


def read_text(path):
    """整读文本文件; 不存在返回 ""。"""
    if not path or not os.path.exists(path):
        return ""
    with io.open(path, encoding="utf-8", errors="replace") as fp:
        return fp.read()


def diag(err_path):
    """提取标准错误输出中的最后两条编译诊断。"""
    txt = read_text(err_path)
    if not txt:
        return ""
    hits = [l.strip() for l in txt.splitlines() if "杂鱼" in l]
    if hits:
        return " | ".join(hits[-2:])
    tail = [l.strip() for l in txt.splitlines() if l.strip()]
    return " | ".join(tail[-2:])


def read_lines(path):
    if not path or not os.path.exists(path):
        return []
    with io.open(path, encoding="utf-8", errors="replace") as fp:
        return [l.rstrip("\r") for l in fp.read().splitlines()]


# 编译器 / 输出目录解析(供单测直接调用)

def resolve_compiler(root=None, env=None, explicit=None):
    """解析编译器路径: --cc > ATL_TEST_CC > <root>/AT-V2.exe。

    相对路径按仓库根解析; 不存在则抛 GateConfigError。
    """
    root = os.path.abspath(root or ROOT)
    env = os.environ if env is None else env
    raw = explicit or env.get("ATL_TEST_CC") or os.path.join(root, DEFAULT_CC_NAME)
    path = os.path.abspath(raw if os.path.isabs(raw) else os.path.join(root, raw))
    if not os.path.isfile(path):
        raise GateConfigError(
            "编译器不存在: %s (用 --cc 或环境变量 ATL_TEST_CC 指定)" % path)
    return path


def _validate_output_root(path, root):
    """输出根必须是安全的"专门目录", 不能是仓库/源码树/盘符根/用户主目录。"""
    root_real = os.path.realpath(root)
    p_real = os.path.realpath(path)
    if os.path.lexists(path) and not os.path.isdir(path):
        raise GateConfigError("输出目录已存在且不是目录: %s" % path)
    if os.path.normcase(p_real) == os.path.normcase(root_real):
        raise GateConfigError("输出目录不能是仓库根: %s" % path)
    if is_within(root_real, p_real):
        raise GateConfigError("输出目录不能是仓库根的上级: %s" % path)
    drive, tail = os.path.splitdrive(p_real)
    if tail in ("", os.sep, os.altsep):
        raise GateConfigError("输出目录不能是盘符根: %s" % path)
    home = os.path.expanduser("~")
    if home and os.path.normcase(p_real) == os.path.normcase(os.path.realpath(home)):
        raise GateConfigError("输出目录不能是用户主目录: %s" % path)
    source_tree = os.path.realpath(os.path.join(root_real, "测试"))
    if is_within(p_real, source_tree):
        raise GateConfigError("输出目录不能放在测试源码树内: %s" % path)
    return path


def resolve_output_root(root=None, env=None, explicit=None):
    """输出根目录: --out > ATL_TEST_OUT > <root>/_T2/_native_gate。

    每次运行仍由 make_run_dir() 在其下创建唯一子目录, 因此复用输出根不会覆盖旧结果。
    """
    root = os.path.abspath(root or ROOT)
    env = os.environ if env is None else env
    raw = explicit or env.get("ATL_TEST_OUT") or os.path.join(root, DEFAULT_OUT_REL)
    path = os.path.abspath(raw if os.path.isabs(raw) else os.path.join(root, raw))
    return _validate_output_root(path, root)


def make_run_dir(out_root, run_id=None, clock=None, pid=None):
    """为当前进程创建独立目录，返回绝对路径。"""
    os.makedirs(out_root, exist_ok=True)
    if run_id is None:
        clock = clock or time
        run_id = "%s_%d" % (clock.strftime("%Y%m%d_%H%M%S"),
                            os.getpid() if pid is None else pid)
    run_id = str(run_id)
    if run_id in (".", "..") or os.sep in run_id \
            or (os.altsep and os.altsep in run_id):
        raise GateConfigError("非法 run id: %r" % run_id)
    candidate = os.path.join(out_root, run_id)
    base = run_id
    n = 1
    while os.path.lexists(candidate):
        n += 1
        candidate = os.path.join(out_root, "%s_%d" % (base, n))
    os.makedirs(candidate)
    marker = os.path.join(candidate, RUN_MARKER)
    with io.open(marker, "w", encoding="utf-8", newline="\n") as fp:
        json.dump({"run_id": os.path.basename(candidate),
                   "created": time.strftime("%Y-%m-%dT%H:%M:%S"),
                   "pid": os.getpid()}, fp, ensure_ascii=False)
    return candidate


# 安全删除 / 仓库临时产物隔离

def is_within(path, root):
    """realpath 后判断 path 是否等于 root 或位于其下(大小写按平台)。"""
    p = os.path.normcase(os.path.realpath(os.path.abspath(path)))
    r = os.path.normcase(os.path.realpath(os.path.abspath(root)))
    if p == r:
        return True
    return p.startswith(os.path.join(r, ""))


def _is_reparse_point(path):
    try:
        st = os.lstat(path)
    except OSError:
        return False
    attrs = getattr(st, "st_file_attributes", 0)
    flag = getattr(stat, "FILE_ATTRIBUTE_REPARSE_POINT", 0x400)
    return bool(attrs & flag)


def _contains_reparse_point(path):
    for base, dirs, files in os.walk(path):
        for name in dirs + files:
            if _is_reparse_point(os.path.join(base, name)):
                return True
    return False


def _rm_error(func, path, exc_info):
    """rmtree 默认处理: Windows 只读文件/目录先去掉只读位再重试。"""
    try:
        os.chmod(path, stat.S_IWRITE)
        func(path)
    except Exception:
        raise


def _unique_path(base):
    """返回一个当前不存在的路径(base / base_2 / base_3 ...)。"""
    if not os.path.lexists(base):
        return base
    n = 1
    while True:
        candidate = "%s_%d" % (base, n)
        if not os.path.lexists(candidate):
            return candidate
        n += 1


def safe_remove(path, allowed_root):
    """只删除 allowed_root 内的普通文件/目录; 拒绝越界与重解析点。

    返回 True=确实删除了, False=本来就不存在。
    """
    p = os.path.abspath(path)
    if not is_within(p, allowed_root):
        raise GateConfigError("拒绝删除隔离目录之外的路径: %s" % p)
    allowed_real = os.path.normcase(os.path.realpath(os.path.abspath(allowed_root)))
    p_real = os.path.normcase(os.path.realpath(p))
    if p_real == allowed_real:
        raise GateConfigError("拒绝删除隔离根目录本身: %s" % p)
    if not os.path.lexists(p):
        return False
    if os.path.islink(p):
        try:
            os.unlink(p)
        except PermissionError:
            os.chmod(p, stat.S_IWRITE)
            os.unlink(p)
        return True
    if _is_reparse_point(p):
        raise GateConfigError("拒绝删除重解析点(junction/symlink): %s" % p)
    real = os.path.realpath(p)
    if not is_within(real, allowed_root):
        raise GateConfigError("拒绝删除指向隔离目录之外的链接: %s" % p)
    if os.path.isdir(p):
        if _contains_reparse_point(p):
            raise GateConfigError("目录内含重解析点, 拒绝删除: %s" % p)
        if sys.version_info >= (3, 12):
            shutil.rmtree(p, onexc=_rm_error)
        else:
            shutil.rmtree(p, onerror=_rm_error)
    else:
        try:
            os.remove(p)
        except PermissionError:
            os.chmod(p, stat.S_IWRITE)
            os.remove(p)
    return True


def _norm_rel(rel):
    return rel.replace("/", os.sep)


def quarantine_repo_temp(rel_paths, root, run_dir, state=None):
    """将已有临时文件移入 _quarantine，返回恢复清单。"""
    root = os.path.abspath(root)
    run_dir = os.path.abspath(run_dir)
    qroot = os.path.join(run_dir, "_quarantine")
    if state is None:
        state = {}
    state.setdefault("protected", [])
    state.setdefault("skipped", [])
    manifest = state.setdefault("manifest", [])
    for rel in rel_paths:
        src = os.path.abspath(os.path.join(root, _norm_rel(rel)))
        try:
            if not is_within(src, root):
                print("[warn] 跳过越界临时路径: %s" % src)
                state["skipped"].append(rel)
                continue
            if not os.path.lexists(src):
                continue
            if _is_reparse_point(src):
                # 链接/热更新点移动后仍指向原目标, 用例写入会穿透到用户原件。
                print("[warn] 跳过热更新点(移动无法隔离, 不删除): %s" % src)
                state["protected"].append(rel)
                continue
            if os.path.isdir(src) and _contains_reparse_point(src):
                print("[warn] 目录内含热更新点, 移动后写入会穿透, 不隔离: %s" % src)
                state["protected"].append(rel)
                continue
            dst = os.path.join(qroot, _norm_rel(rel))
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            if os.path.lexists(dst):
                safe_remove(dst, qroot)
            shutil.move(src, dst)
            manifest.append({"rel": rel,
                             "kind": "dir" if os.path.isdir(dst) else "file"})
        except Exception as exc:
            if rel not in state["protected"] and os.path.lexists(src):
                state["protected"].append(rel)
            print("[warn] 无法隔离 %s(原件保留原地, 本次不删除): %s" % (src, exc))
    if manifest:
        try:
            os.makedirs(qroot, exist_ok=True)
            with io.open(os.path.join(qroot, "_manifest.json"), "w",
                         encoding="utf-8", newline="\n") as fp:
                json.dump(manifest, fp, ensure_ascii=False, indent=2)
        except Exception as exc:
            print("[warn] 无法写隔离清单(内存中仍会归还): %s" % exc)
    if state.get("protected"):
        try:
            os.makedirs(qroot, exist_ok=True)
            with io.open(os.path.join(qroot, "_protected.json"), "w",
                         encoding="utf-8", newline="\n") as fp:
                json.dump(state["protected"], fp, ensure_ascii=False, indent=2)
        except Exception as exc:
            print("[warn] 无法写受保护清单: %s" % exc)
    return manifest


def _clear_run_created(src, root, run_dir, rel, failures):
    """清理测试产物，无法删除的文件转移至 _leftover。"""
    if not os.path.lexists(src):
        return True
    try:
        safe_remove(src, root)
        return True
    except Exception as exc:
        leftover = _unique_path(os.path.join(run_dir, "_leftover", _norm_rel(rel)))
        try:
            os.makedirs(os.path.dirname(leftover), exist_ok=True)
            shutil.move(src, leftover)
            print("[warn] 本次产物无法删除, 已移到 %s (原件仍会归还)" % leftover)
            return True
        except Exception as exc2:
            failures.append({"rel": rel, "stage": "clear",
                             "error": str(exc), "move_error": str(exc2)})
            print("[warn] 无法清走本次产物 %s: %s / %s" % (src, exc, exc2))
            return False


def cleanup_and_restore_repo_temp(rel_paths, root, run_dir, manifest,
                                  protected=None, pre_existing=None, state=None):
    """清理测试产物，按清单还原原文件。"""
    root = os.path.abspath(root)
    run_dir = os.path.abspath(run_dir)
    saved = {e["rel"]: e for e in (manifest or [])}
    protected = set(protected or ())
    pre_existing = set(pre_existing or ())
    if state is None:
        state = {}
    failures = []
    restored = 0
    for rel in rel_paths:
        src = os.path.abspath(os.path.join(root, _norm_rel(rel)))
        if not is_within(src, root):
            print("[warn] 跳过越界临时路径: %s" % src)
            failures.append({"rel": rel, "stage": "bounds", "error": "越界"})
            continue
        entry = saved.get(rel)
        if entry:
            if not _clear_run_created(src, root, run_dir, rel, failures):
                continue
            kept = os.path.join(run_dir, "_quarantine", _norm_rel(rel))
            if not os.path.lexists(kept):
                failures.append({"rel": rel, "stage": "restore",
                                 "error": "隔离原件缺失: %s" % kept})
                print("[warn] 隔离原件缺失, 无法归还 %s (期望在 %s)" % (src, kept))
                continue
            try:
                os.makedirs(os.path.dirname(src), exist_ok=True)
                shutil.move(kept, src)
                restored += 1
            except Exception as exc:
                failures.append({"rel": rel, "stage": "restore",
                                 "error": str(exc), "kept": kept})
                print("[warn] 无法归还 %s(原内容见 %s): %s" % (src, kept, exc))
            continue
        if rel in protected or rel in pre_existing:
            print("[warn] %s 运行前已存在且未被隔离, 保持原地; "
                  "本次不删除/不覆盖" % src)
            continue
        # 仅清理测试期间创建的文件。
        if os.path.lexists(src):
            try:
                safe_remove(src, root)
            except Exception as exc:
                failures.append({"rel": rel, "stage": "leftover", "error": str(exc)})
                print("[warn] 无法清理本次产物 %s: %s" % (src, exc))
    state["restore_failed"] = list(state.get("restore_failed") or []) + failures
    state["restored"] = restored
    state["expected"] = len(saved)
    return restored


# 输出断言

def parse_expected_lines(text):
    """从源码文本解析 `// 期望:` / `//期望:` / `#期望:` 行(只看前 300 行)。"""
    out = []
    for ln in text.splitlines()[:EXPECT_SCAN_LINES]:
        m = EXPECT_RE.match(ln)
        if m:
            out.append(m.group(1))
    return out


def expected_lines(path):
    with io.open(path, encoding="utf-8", errors="replace") as fp:
        return parse_expected_lines(fp.read())


@dataclasses.dataclass(frozen=True)
class MatchResult:
    ok: bool
    mode: str
    reason: str = ""
    missing: tuple = ()          # 去重后的缺失期望行(用于备注)
    missing_count: int = 0       # 缺失的期望行出现次数
    out_of_order: tuple = ()     # 从第一个顺序不符处开始的期望行
    unexpected: tuple = ()       # exact 模式下 stdout 多出的行


@dataclasses.dataclass(frozen=True)
class OutputJudgement:
    verdict: str
    note: str
    match: object = None
    ignored_env: int = 0


def match_output(expected, actual, mode=MODE_PARTIAL):
    """期望行 vs stdout 行的匹配。

    partial: 多重集合包含(重复次数必须够, 顺序不限, 允许多余 stdout 行)。
    strict : partial + 期望行按顺序出现(子序列; 允许多余 stdout 行)。
    exact  : strict + stdout 与期望逐行完全相等(不允许多余行)。
    """
    if mode not in MODES:
        raise ValueError("未知断言模式: %r" % (mode,))
    expected = list(expected)
    actual = list(actual)

    ce = collections.Counter(expected)
    ca = collections.Counter(actual)
    deficits = {line: ce[line] - ca[line]
                for line in ce if ca[line] < ce[line]}
    if deficits:
        # 保持期望声明顺序去重, 便于人读
        missing = []
        for line in expected:
            if line in deficits and line not in missing:
                missing.append(line)
        return MatchResult(False, mode,
                           "缺少期望行: %s" % (" / ".join(missing[:5])),
                           missing=tuple(missing),
                           missing_count=sum(deficits.values()))

    if mode == MODE_PARTIAL:
        return MatchResult(True, mode)

    pos = 0
    fail_at = None
    for i, line in enumerate(expected):
        try:
            pos = actual.index(line, pos) + 1
        except ValueError:
            fail_at = i
            break
    if fail_at is not None:
        tail = tuple(expected[fail_at:])
        return MatchResult(False, mode,
                           "第 %d 条期望行顺序不符: %s"
                           % (fail_at + 1, line),
                           out_of_order=tail)

    if mode == MODE_STRICT:
        return MatchResult(True, mode)

    if actual != expected:
        extra = tuple((ca - ce).elements())
        return MatchResult(False, mode,
                           "输出与期望不逐行相等(stdout 多出 %d 行)" % len(extra),
                           unexpected=extra)
    return MatchResult(True, mode)


def judge_output(expected_all, actual, mode=MODE_PARTIAL, ignore=None):
    """结合"空断言/零输出/环境相关行"给出判定与备注。"""
    expected_all = list(expected_all)
    actual = list(actual)
    if ignore is None:
        ignore = ENV_SPECIFIC
    effective = [e for e in expected_all if not ignore.search(e)] \
        if ignore is not None else list(expected_all)
    ignored = len(expected_all) - len(effective)

    if not expected_all:
        note = "stdout %d 行; 用例无 `// 期望:` 输出断言" % len(actual)
        if mode == MODE_PARTIAL:
            return OutputJudgement(PASS_EXIT_ONLY, note + ", 仅按退出码通过", None, ignored)
        return OutputJudgement("严格模式: 缺输出断言",
                               note + ", strict/exact 要求至少一条输出断言",
                               None, ignored)
    if not effective:
        return OutputJudgement("断言集为空(期望行均为环境相关)",
                               "解析到 %d 行期望, 但全部命中 ENV_SPECIFIC" % len(expected_all),
                               None, ignored)
    if not actual:
        return OutputJudgement("零输出(期望 %d 行)" % len(effective),
                               "stdout 为空, 但用例声明了 %d 行期望" % len(effective),
                               None, ignored)

    m = match_output(effective, actual, mode)
    if m.ok:
        note = ""
        if ignored:
            note = "[忽略环境相关期望 %d 行]" % ignored
        return OutputJudgement(PASS, note, m, ignored)

    if m.missing_count:
        verdict = "输出不符(缺 %d 行)" % m.missing_count
        note = "缺: " + " / ".join(m.missing[:3])
    elif m.out_of_order:
        verdict = "输出不符(顺序不符)"
        note = "顺序: " + " / ".join(m.out_of_order[:2])
    elif m.unexpected:
        verdict = "输出不符(严格模式: 多 %d 行)" % len(m.unexpected)
        note = "多: " + " / ".join(m.unexpected[:2])
    else:
        verdict = "输出不符"
        note = m.reason
    if ignored:
        note = (note + " [忽略环境相关期望 %d 行]" % ignored).strip()
    return OutputJudgement(verdict, note, m, ignored)


# 自校验契约判定(SELF_CHECK: 按确切用例名, 不解析 .at 正文)

def self_check_for(base):
    """按用例全名查找断言。未匹配时返回 None。"""
    return SELF_CHECK.get(base)


def _self_check_hits(markers, actual):
    """每个 OK 标识 -> 首次命中的 stdout 行号(-1 = 缺失)。

    数字边界: "OK1" + (?!\\d) 不会命中 "OK10"/"OK11", 避免标识被前缀顶替。
    """
    hits = {}
    for marker in markers:
        rx = re.compile(re.escape(marker) + r"(?!\d)")
        hit = -1
        for i, line in enumerate(actual):
            if rx.search(line):
                hit = i
                break
        hits[marker] = hit
    return hits


def judge_self_check(spec, actual, mode=MODE_PARTIAL):
    """自校验契约判定: 源码里明确的预期 vs stdout。"""
    if mode not in MODES:
        raise ValueError("未知断言模式: %r" % (mode,))
    actual = list(actual)
    markers = tuple(spec.get("ok") or ())
    lines = tuple(spec.get("lines") or ())
    forbidden = tuple(spec.get("forbidden") or ())
    if not markers and not lines:
        return OutputJudgement("自校验契约配置错误(空契约)",
                               "spec 既无 ok 也无 lines", None)

    bad = [ln for ln in actual if any(tok and tok in ln for tok in forbidden)]
    if bad:
        hit_tokens = [tok for tok in forbidden
                      if any(tok in ln for ln in bad)]
        return OutputJudgement(
            "自校验不符(出现 %s)" % " / ".join(hit_tokens),
            "自校验失败行: " + " / ".join(bad[:2]), None)

    if lines:
        m = match_output(lines, actual, mode)
        if not m.ok:
            if m.missing_count:
                verdict = "自校验不符(明确输出缺 %d 行)" % m.missing_count
                note = "缺: " + " / ".join(m.missing[:3])
            elif m.out_of_order:
                verdict = "自校验不符(明确输出顺序不符)"
                note = "顺序: " + " / ".join(m.out_of_order[:2])
            elif m.unexpected:
                verdict = ("自校验不符(严格模式: 明确输出多 %d 行)"
                           % len(m.unexpected))
                note = "多: " + " / ".join(m.unexpected[:2])
            else:
                verdict = "自校验不符(明确输出不符)"
                note = m.reason
            return OutputJudgement(verdict, note, m)

    hits = _self_check_hits(markers, actual) if markers else {}
    missing = [mk for mk in markers if hits.get(mk, -1) < 0]
    if missing:
        return OutputJudgement(
            "自校验不符(缺 OK 标识 %d 个)" % len(missing),
            "缺: " + " / ".join(missing[:5]), None)

    if mode in (MODE_STRICT, MODE_EXACT):
        prev = -1
        for mk in markers:
            if hits[mk] <= prev:
                return OutputJudgement(
                    "自校验不符(OK 标识顺序不符)",
                    "顺序自 %s 起不符" % mk, None)
            prev = hits[mk]

    if mode == MODE_EXACT and markers and not lines:
        matched = []
        for ln in actual:
            found = [mk for mk in markers
                     if re.search(re.escape(mk) + r"(?!\d)", ln)]
            if len(found) != 1:
                return OutputJudgement(
                    "自校验不符(严格模式: 多出/无法识别的行)",
                    "行: " + ln[:120], None)
            matched.append(found[0])
        if matched != list(markers):
            return OutputJudgement(
                "自校验不符(严格模式: stdout 与 OK 标识不是一一对应)",
                "得到: " + " / ".join(matched[:5]), None)

    parts = []
    if markers:
        parts.append("%d 个 OK 标识" % len(markers))
    if lines:
        parts.append("%d 行明确输出" % len(lines))
    note = "自校验契约: " + " / ".join(parts) + " 齐备"
    if forbidden:
        note += ", 无 " + " / ".join(forbidden)
    return OutputJudgement(PASS, note, None)


def judge_case_output(base, expected, actual, mode=MODE_PARTIAL):
    """`// 期望:` 行 + 自校验契约的联合判定(两者都有时要同时满足)。"""
    spec = self_check_for(base)
    if spec is None:
        return judge_output(expected, actual, mode)
    j_self = judge_self_check(spec, actual, mode)
    if not expected:
        return j_self
    j_src = judge_output(expected, actual, mode)
    if j_src.verdict == PASS and j_self.verdict == PASS:
        note = j_self.note
        if j_src.note:
            note = (note + "; " + j_src.note).strip()
        return OutputJudgement(PASS, note, j_self.match)
    if j_self.verdict == PASS:
        return j_src
    if j_src.verdict == PASS:
        return j_self
    return OutputJudgement(j_self.verdict,
                           (j_self.note + "; " + j_src.note).strip(),
                           j_self.match)


# 负向契约

def negative_verdict(returncode, asm_bytes, diagnostic_text, keyword):
    """检查负向用例的编译退出码及错误信息。"""
    if returncode == TIMEOUT_CODE:
        return "负向契约不符(编译超时)"
    if is_crash(returncode):
        return "负向契约不符(编译崩溃 %s)" % format_exit_code(returncode)
    if returncode == 0:
        if asm_bytes > 0:
            return "负向契约不符(意外编译成功)"
        return "负向契约不符(编译退出0但无 asm 产物)"
    if keyword and keyword in (diagnostic_text or ""):
        return NEG_PASS
    return "负向契约不符(缺关键字 %s)" % keyword


# 子进程

def _kill_tree(pid):
    """超时后强杀整棵进程树。"""
    try:
        subprocess.run(["taskkill", "/F", "/T", "/PID", str(pid)],
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL,
                       timeout=20)
    except Exception:
        pass


def sh(cmd, cwd, timeout, out_path, err_path, stdin_path=None):
    """跑一条命令: stdout -> out_path, stderr -> err_path。返回 (rc, 秒)。

    编译器的汇编走 stdout、诊断走 stderr, 两者绝不能合并(合并会污染汇编流)。
    stdin_path: 需要喂标准输入的用例(输入/系统.调用 等)用它; 其余给 DEVNULL。
    (run_tests_atv1.ps1:158-162 也是这么喂 hello/world/42 的 —— 不喂就会卡在读输入。)
    """
    t0 = time.time()
    with open(out_path, "wb") as fo, open(err_path, "wb") as fe:
        fin = open(stdin_path, "rb") if stdin_path else subprocess.DEVNULL
        p = None
        try:
            p = subprocess.Popen(cmd, cwd=cwd, stdout=fo, stderr=fe, stdin=fin)
            try:
                p.wait(timeout=timeout)
                rc = p.returncode
            except subprocess.TimeoutExpired:
                rc = TIMEOUT_CODE
                _kill_tree(p.pid)
                try:
                    p.kill()
                except Exception:
                    pass
                try:
                    p.wait(timeout=15)
                except Exception:
                    pass
            except BaseException:
                if p is not None:
                    _kill_tree(p.pid)
                    try:
                        p.kill()
                    except Exception:
                        pass
                    try:
                        p.wait(timeout=15)
                    except BaseException:
                        pass
                raise
        finally:
            if stdin_path:
                fin.close()
    return rc, time.time() - t0


# 用例执行

@dataclasses.dataclass
class GatePaths:
    root: str
    td: str
    compiler: str
    out: str
    log: str
    stdin_feed: str = None


class CaseRunner:
    """编译、汇编、链接并执行单个用例，核对运行结果。"""

    def __init__(self, paths, strict=False, exact=False, sh_func=None):
        self.paths = paths
        self.mode = MODE_EXACT if exact else (MODE_STRICT if strict else MODE_PARTIAL)
        self._sh = sh_func or sh

    # 返回 (row dict, mark, msg)
    def run(self, f):
        p = self.paths
        base = case_base(f)
        src = os.path.join(p.td, f)
        with io.open(src, encoding="utf-8", errors="replace") as fp:
            text = fp.read()
        exp = parse_expected_lines(text)
        contract = self_check_for(base)
        contract_items = (len(contract.get("ok") or ())
                          + len(contract.get("lines") or ())) if contract else 0
        need_obj = extra_objs(text)
        r = {"用例": f, "期望": len(exp) + contract_items,
             "附加obj": ",".join(need_obj)}
        if base in FROZEN:
            r["判定"] = FROZEN_SKIP
            r["备注"] = "frozen: AUI/legacy v1 internal contract; skipped before compile/run"
            return r, "--", ""

        asm = os.path.join(p.out, base + ".asm")
        obj = os.path.join(p.out, base + ".obj")
        exe = os.path.join(p.out, base + ".exe")
        for path in (asm, obj, exe):
            try:
                safe_remove(path, p.out)
            except Exception as exc:
                print("[warn] 无法清理旧产物 %s: %s" % (path, exc))
        c_err = os.path.join(p.log, base + ".cerr")

        rc, _ = self._sh([p.compiler, src], p.td, T_COMPILE, asm, c_err)
        r["编译"] = rc
        r["asm字节"] = os.path.getsize(asm) if os.path.exists(asm) else 0

        if base in NEGATIVE:
            # 关键字核对用完整 stderr: 诊断行不一定带"杂鱼"前缀(链接/部分语义错误)。
            verdict = negative_verdict(rc, r["asm字节"], read_text(c_err),
                                       NEGATIVE[base])
            r["判定"] = verdict
            note = diag(c_err)[-220:]
            r["备注"] = note
            if verdict == NEG_PASS:
                return r, "--", ""
            return r, "!!  ", (note or verdict)[:90]

        fail = step_failure("编译", rc, r["asm字节"], T_COMPILE)
        if fail:
            r["判定"] = fail
            r["备注"] = diag(c_err)[-220:]
            return r, "!!  ", r["备注"][:80]

        aout = os.path.join(p.log, base + ".aout")
        aerr = os.path.join(p.log, base + ".aerr")
        rc, _ = self._sh([p.compiler, "-obj", asm, "-out=" + obj], p.td, T_ASM,
                         aout, aerr)
        r["汇编"] = rc
        r["obj字节"] = os.path.getsize(obj) if os.path.exists(obj) else 0
        fail = step_failure("汇编", rc, r["obj字节"], T_ASM)
        if fail:
            r["判定"] = fail
            r["备注"] = diag(aerr)[-220:]
            return r, "!!  ", r["备注"][:80]

        missing = [o for o in need_obj
                   if not os.path.exists(os.path.join(p.root, o))]
        # 附加 obj 必须给绝对路径: 子进程 cwd 是 测试/, 相对名会解析不到
        cmd = ([p.compiler, "-link", obj]
               + [os.path.join(p.root, o) for o in need_obj if o not in missing]
               + ["-out=" + exe])
        lou = os.path.join(p.log, base + ".lout")
        lerr = os.path.join(p.log, base + ".lerr")
        rc, _ = self._sh(cmd, p.td, T_LINK, lou, lerr)
        r["链接"] = rc
        r["exe字节"] = os.path.getsize(exe) if os.path.exists(exe) else 0
        fail = step_failure("链接", rc, r["exe字节"], T_LINK)
        if fail:
            r["判定"] = fail
            r["备注"] = diag(lerr)[-260:]
            if missing:
                r["备注"] = ("缺少附加 obj %s; " % ",".join(missing)) + r["备注"]
            return r, "!!  ", r["备注"][:90]

        tmo = RUN_TIMEOUT.get(base, T_RUN)
        r_out = os.path.join(p.log, base + ".out")
        r_err = os.path.join(p.log, base + ".rerr")
        rc, _ = self._sh([exe] + ARGS.get(base, []), p.td, tmo, r_out, r_err,
                         p.stdin_feed)
        r["运行"] = rc
        retried = False
        if rc == TIMEOUT_CODE and base not in INTERACTIVE:
            # 失败用例最多重试一次。
            retried = True
            r["重试"] = 1
            rc, _ = self._sh([exe] + ARGS.get(base, []), p.td, tmo, r_out, r_err,
                             p.stdin_feed)
            r["运行"] = rc

        if rc == TIMEOUT_CODE and base in INTERACTIVE:
            r["判定"] = NEED_MANUAL
            r["备注"] = "弹 GUI 输入框/模态框, 自动化下必然超时"
        elif rc == TIMEOUT_CODE:
            r["判定"] = "运行超时(>%ds)" % tmo
            r["备注"] = ("首次超时, 重试后仍超时" if retried else "首次超时")
        elif is_crash(rc):
            r["判定"] = "运行崩溃(%s)" % format_exit_code(rc)
            r["备注"] = diag(r_err)[-220:]
            if retried:
                r["备注"] = ("首次超时, 重试后崩溃; " + r["备注"]).strip()
        elif rc != 0:
            r["判定"] = "运行退出%d" % rc
            r["备注"] = diag(r_err)[-220:]
            if retried:
                r["备注"] = ("首次超时, 重试后仍退出%d; " % rc + r["备注"]).strip()
        else:
            got = read_lines(r_out)
            j = judge_case_output(base, exp, got, self.mode)
            r["判定"] = j.verdict
            r["备注"] = j.note
            if retried:
                r["备注"] = ("首次超时, 重试后退出0; " + r["备注"]).strip()
            if j.match is not None and not j.match.ok:
                r["备注"] = r["备注"][:260]

        gate = is_gate_case(f)
        mark = "OK  " if r["判定"] in PASS_VERDICTS \
            else ("--" if (not gate or r["判定"] == NEED_MANUAL) else "!!  ")
        return r, mark, ("" if r["判定"] in PASS_VERDICTS else r.get("备注", "")[:80])


# 附加 obj 规则

def extra_objs(src_text):
    need = []
    for rx, obj in EXTRA_OBJ_RULES:
        if rx.search(src_text) and obj not in need:
            need.append(obj)
    if ("runtime.obj" in need or "atl_ui.obj" in need or "atl_gl.obj" in need) \
            and "atl_lib.obj" not in need:
        need.append("atl_lib.obj")
    return need


# 报告

def _report_counts(rows):
    gate_rows = [r for r in rows if is_gate_case(r.get("用例", ""))]
    gate_ok = [r for r in gate_rows if r.get("判定") in PASS_VERDICTS]
    asserted = [r for r in gate_ok if r.get("判定") in (PASS, NEG_PASS)]
    weak = [r for r in gate_ok if r.get("判定") == PASS_EXIT_ONLY]
    interactive = [r for r in rows
                   if case_base(r.get("用例", "")) in INTERACTIVE]
    manual = [r for r in rows if os.path.basename(r.get("用例", "")).startswith("_")]
    frozen = [r for r in rows if case_base(r.get("用例", "")) in FROZEN]
    return {
        "gate_rows": gate_rows,
        "gate_ok": gate_ok,
        "asserted": asserted,
        "weak": weak,
        "interactive": interactive,
        "manual": manual,
        "frozen": frozen,
        "failed": [r for r in gate_rows if r.get("判定") not in PASS_VERDICTS],
    }


def write_reports(rows, run_dir, compiler, elapsed, mode, jobs,
                  exit_code=None, notes=None):
    counts = _report_counts(rows)
    gate_rows = counts["gate_rows"]
    gate_ok = counts["gate_ok"]
    asserted = counts["asserted"]
    weak = counts["weak"]
    interactive = counts["interactive"]
    manual = counts["manual"]
    frozen = counts["frozen"]
    real_asserted = [r for r in asserted if r["判定"] == PASS]
    neg_asserted = [r for r in asserted if r["判定"] == NEG_PASS]
    if exit_code is None:
        exit_code = compute_exit_code(rows)

    keys = ["用例", "编译", "汇编", "链接", "运行", "判定", "asm字节", "obj字节",
            "exe字节", "期望", "附加obj", "备注"]
    with io.open(os.path.join(run_dir, "_结果.tsv"), "w",
                 encoding="utf-8", newline="") as fp:
        fp.write("\t".join(keys) + "\n")
        for r in rows:
            fp.write("\t".join(str(r.get(k, "")).replace("\t", " ").replace("\n", " ")
                               for k in keys) + "\n")

    try:
        compiler_size = os.path.getsize(compiler)
    except OSError:
        compiler_size = -1
    with io.open(os.path.join(run_dir, "_汇总.md"), "w",
                 encoding="utf-8", newline="") as fp:
        fp.write("# 测试/ 原生门禁结果 (AT-V2.exe, 纯自研链)\n\n")
        fp.write("- 编译器: `%s` (%d B)\n" % (compiler, compiler_size))
        fp.write("- 输出目录: `%s`\n" % run_dir)
        fp.write("- 输出断言模式: **%s** (partial=顺序不限/重复必须够; "
                 "strict=按声明顺序; exact=逐行完全相等)\n" % mode)
        fp.write("- 并行度: %d\n" % jobs)
        fp.write("- 流程: 编译 -> `-obj` -> `-link`(+附加 obj) -> 运行 -> 输出断言\n")
        fp.write("- 总耗时 %.1f 分钟\n\n" % (elapsed / 60))
        fp.write("## 门禁结论\n\n")
        fp.write("| 项 | 数量 |\n|---|---|\n")
        fp.write("| 门禁用例 | %d |\n" % len(gate_rows))
        fp.write("| 通过 | **%d** |\n" % len(gate_ok))
        fp.write("| 有输出断言通过(实跑) | %d |\n" % len(real_asserted))
        fp.write("| 仅退出码通过(无输出断言, 弱通过) | %d |\n" % len(weak))
        fp.write("| 负向契约通过(应编译失败) | %d |\n" % len(neg_asserted))
        fp.write("| 失败 | **%d** |\n" % len(counts["failed"]))
        fp.write("| 需人工交互(不计) | %d |\n" % len(interactive))
        fp.write("| 冻结(不计) | %d |\n" % len(frozen))
        fp.write("| 手工(不计) | %d |\n" % len(manual))
        fp.write("| 门禁退出码 | %d |\n" % exit_code)
        if notes:
            fp.write("\n")
            for line in notes:
                fp.write("- %s\n" % line)
        fp.write("\n## 明细\n\n| # | 用例 | 判定 | 备注 |\n|---|---|---|---|\n")
        for i, r in enumerate(rows, 1):
            fp.write("| %d | %s | %s | %s |\n"
                     % (i, r["用例"], r["判定"],
                        (r.get("备注", "") or "")[:120]
                        .replace("|", "/").replace("\n", " ")))
        fp.write("\n> 冻结名单见 `AUI_FROZEN.md`; 负向契约、附加 obj 规则与输出断言三种模式"
                 "见 `run_tests_native.py` 头部注释。\n")

    with io.open(os.path.join(run_dir, "_失败归因.md"), "w",
                 encoding="utf-8", newline="") as fp:
        fp.write("# 失败归因(自动生成)\n\n")
        n = 0
        for r in rows:
            if not is_gate_case(r.get("用例", "")):
                continue
            if r.get("判定") in PASS_VERDICTS:
                continue
            n += 1
            fp.write("- **%s** — %s\n" % (r["用例"], r["判定"]))
            if r.get("备注"):
                fp.write("  - `%s`\n" % r["备注"][:300])
        if n == 0:
            fp.write("(无)\n")


# CLI

def parse_args(argv=None):
    ap = argparse.ArgumentParser(
        prog="run_tests_native.py",
        description="Atlanage 原生门禁(AT-V2 自研链); 不构建编译器, 输出隔离到独立 run 目录")
    ap.add_argument("filters", nargs="*",
                    help="只跑名字里含这些片段的用例(点名即执行, 含手工)")
    ap.add_argument("--jobs", type=int, default=None,
                    help="并行度(默认 min(8, CPU 核数))")
    ap.add_argument("--manual", action="store_true",
                    help="连 `_` 开头的手工/会开窗夹具一起跑")
    ap.add_argument("--list", dest="list_only", action="store_true",
                    help="只打印用例分类, 不执行")
    ap.add_argument("--no-clean", dest="no_clean", action="store_true",
                    help="不隔离/清理仓库里的 atp 包管理临时产物")
    ap.add_argument("--strict", action="store_true",
                    help="输出断言按声明顺序校验(ordered subsequence)")
    ap.add_argument("--exact", action="store_true",
                    help="输出必须与期望逐行完全一致(implies --strict)")
    ap.add_argument("--cc", default=None,
                    help="编译器路径(默认 AT-V2.exe, 也可用 ATL_TEST_CC)")
    ap.add_argument("--out", default=None,
                    help="输出根目录(默认 _T2/_native_gate; 也可用 ATL_TEST_OUT)")
    return ap.parse_args(argv)


def discover_cases():
    if not os.path.isdir(TD):
        raise GateConfigError("测试目录不存在: %s" % TD)
    return sorted(f for f in os.listdir(TD) if f.endswith(".at"))


def _one_line(value, limit=None):
    """把可能带换行的文本压成一行, 便于控制台/报告表格。"""
    s = str(value).replace("\r", " ").replace("\n", " ")
    return s[:limit] if limit else s


def main(argv=None):
    args = parse_args(argv)
    jobs = max(1, min(8, args.jobs if args.jobs else (os.cpu_count() or 4)))

    try:
        all_cases = discover_cases()
    except GateConfigError as exc:
        print("配置错误: %s" % exc)
        return 2
    if not all_cases:
        print("配置错误: 测试目录里没有 .at 用例")
        return 2

    # list 不执行、不需要编译器; 忽略点名过滤(只做分类展示)。
    if args.list_only:
        print("用例分类(共 %d 个)" % len(all_cases))
        print("=" * 92)
        for f in all_cases:
            base = case_base(f)
            tag = ("负向" if base in NEGATIVE else
                   "冻结" if base in FROZEN else
                   "交互" if base in INTERACTIVE else
                   "手工" if f.startswith("_") else "门禁")
            print("   %-6s %s" % (tag, f))
        return 0

    only = list(args.filters)
    cases = [f for f in all_cases if any(o in f for o in only)] if only else list(all_cases)
    if not cases:
        print("选择错误: 没有匹配的用例: %r" % (only,))
        return 2

    try:
        compiler = resolve_compiler(root=ROOT, env=os.environ, explicit=args.cc)
        out_root = resolve_output_root(root=ROOT, env=os.environ, explicit=args.out)
    except GateConfigError as exc:
        print("配置错误: %s" % exc)
        return 2

    try:
        run_dir = make_run_dir(out_root)
        log_dir = os.path.join(run_dir, "_日志")
        os.makedirs(log_dir, exist_ok=True)
    except OSError as exc:
        print("配置错误: 无法创建输出目录 %s: %s" % (out_root, exc))
        return 2

    global STDIN_FEED
    STDIN_FEED = os.path.join(log_dir, "_stdin.txt")
    with io.open(STDIN_FEED, "w", encoding="utf-8", newline="\n") as fp:
        fp.write("hello\nworld\n42\n")

    # 手工用例（_ 开头）默认不执行
    # 跑到一半桌上弹出 GUI 窗口，还可能把机器拖住。
    want_manual = args.manual or bool(only)
    manual_skipped = [] if want_manual else [f for f in cases if f.startswith("_")]
    selected = [f for f in cases if f not in manual_skipped]

    mode = MODE_EXACT if args.exact else (MODE_STRICT if args.strict else MODE_PARTIAL)
    paths = GatePaths(root=ROOT, td=TD, compiler=compiler, out=run_dir,
                      log=log_dir, stdin_feed=STDIN_FEED)
    runner = CaseRunner(paths, strict=args.strict, exact=args.exact)

    needed_temp = repo_temp_paths_for(selected)
    temp_rels = [] if args.no_clean else list(needed_temp)

    try:
        compiler_size = os.path.getsize(compiler)
    except OSError:
        compiler_size = -1
    print("AT 原生门禁   编译器: %s (%d B)"
          % (os.path.basename(compiler), compiler_size))
    print("输出目录: %s" % run_dir)
    print("断言模式: %s   用例 %d 个 (执行 %d, 跳手工 %d)   附加 obj 规则(去重): %s"
          % (mode, len(cases), len(selected), len(manual_skipped),
             ", ".join(dict.fromkeys(o for _, o in EXTRA_OBJ_RULES))))
    if args.no_clean and needed_temp:
        print("警告: --no-clean: 包管理用例会直接写入仓库临时路径(可能污染): %s"
              % ", ".join(needed_temp))
    elif temp_rels:
        print("仓库临时隔离: %s (仅包管理串行阶段, 结束后归还)" % ", ".join(temp_rels))
    else:
        print("仓库临时隔离: 无需隔离(所选用例不写包管理临时产物)")
    print("=" * 92)

    # 报告顺序按"被选中用例的原始顺序"排; 被跳过的 `_` 手工用例也各就各位。
    order = {f: i for i, f in enumerate(cases)}
    serial = [f for f in selected if SERIAL_CASES.match(f)]
    parallel = [f for f in selected if not SERIAL_CASES.match(f)]
    rows = []
    t_all = time.time()
    total = len(selected)
    done = [0]
    integrity = {"protected": [], "restore_failed": [], "restored": 0, "expected": 0}
    active = {"manifest": None, "done": True, "registered": False}

    def emit(f, r, mark, msg):
        done[0] += 1
        print("%s[%3d/%3d] %-30s %-22s %s"
              % (mark, done[0], total, f, _one_line(r.get("判定")),
                 _one_line(msg, 120)))

    def call_case(f):
        try:
            return runner.run(f)
        except Exception as exc:
            detail = _one_line(exc, 160)
            r = {"用例": f, "判定": "门禁自身异常: %s" % detail,
                 "备注": _one_line(exc, 300)}
            return r, "!!  ", detail

    def run_serial():
        for f in serial:                     # 共享路径 → 一次只跑一个
            r, mark, msg = call_case(f)
            rows.append(r)
            emit(f, r, mark, msg)

    def restore_repo_temp():
        """归还仓库临时文件; 幂等, atexit/finally 都可调用。"""
        if active["done"] or active["manifest"] is None:
            return
        settled = False
        try:
            cleanup_and_restore_repo_temp(
                temp_rels, ROOT, run_dir, active["manifest"],
                protected=integrity.get("protected"),
                pre_existing=integrity.get("pre_existing"), state=integrity)
            settled = True
        except Exception as exc:
            integrity.setdefault("restore_failed", []).append(
                {"rel": "*", "stage": "restore", "error": str(exc)})
            print("[warn] 归还仓库临时文件时异常: %s" % exc)
            settled = True
        finally:
            # 被 Ctrl+C 打断时不置位, 让外层 finally 再试一次
            if settled:
                active["done"] = True

    def atexit_restore():
        try:
            restore_repo_temp()
        except BaseException:
            pass

    try:
        print("并行度 %d（包管理/atp 族 %d 个用例串行跑）"
              % (min(jobs, len(parallel)) if parallel else 1, len(serial)))
        if parallel:
            with concurrent.futures.ThreadPoolExecutor(
                    max_workers=min(jobs, len(parallel))) as pool:
                futs = {pool.submit(call_case, f): f for f in parallel}
                for fut in concurrent.futures.as_completed(futs):
                    f = futs[fut]
                    r, mark, msg = fut.result()
                    rows.append(r)
                    emit(f, r, mark, msg)
        if temp_rels:
            # 隔离前登记已有文件，供中断后恢复。
            integrity["pre_existing"] = [
                rel for rel in temp_rels
                if os.path.lexists(os.path.join(ROOT, _norm_rel(rel)))]
            active["manifest"] = integrity.setdefault("manifest", [])
            active["done"] = False
            atexit.register(atexit_restore)
            active["registered"] = True
            quarantine_repo_temp(temp_rels, ROOT, run_dir, state=integrity)
            blocked = [rel for rel in temp_rels
                       if rel in (integrity.get("protected") or ())]
            try:
                if blocked:
                    # 隔离失败还硬跑 = 直接污染用户文件; 宁可拒绝运行并报环境错误。
                    print("错误: 以下仓库临时路径无法安全隔离, 包管理用例不运行"
                          "(避免污染): %s" % ", ".join(blocked))
                    integrity["restore_failed"].append(
                        {"rel": ",".join(blocked), "stage": "quarantine",
                         "error": "无法安全隔离, 已拒绝运行"})
                    for f in serial:
                        r = {"用例": f, "判定": "未运行(隔离失败)",
                             "备注": "仓库临时路径无法安全隔离: %s"
                                     % ", ".join(blocked)}
                        rows.append(r)
                        emit(f, r, "!!  ", r["备注"])
                else:
                    run_serial()
            finally:
                restore_repo_temp()
                if active["registered"]:
                    try:
                        atexit.unregister(atexit_restore)
                    except Exception:
                        pass
                    active["registered"] = False
        else:
            run_serial()
    finally:
        if not active["done"]:
            restore_repo_temp()
        if active["registered"]:
            try:
                atexit.unregister(atexit_restore)
            except Exception:
                pass
            active["registered"] = False

    # 报告中单列跳过的手工用例。
    for f in manual_skipped:
        rows.append({"用例": f, "判定": SKIP_MANUAL,
                     "备注": "GUI/人工夹具, 默认不执行; 需要时加 --manual 或点名"})
    rows.sort(key=lambda r: order.get(r["用例"], len(order)))

    elapsed = time.time() - t_all
    counts = _report_counts(rows)
    gate_rows = counts["gate_rows"]
    gate_ok = counts["gate_ok"]
    asserted = counts["asserted"]
    weak = counts["weak"]
    interactive = counts["interactive"]
    manual = counts["manual"]
    frozen = counts["frozen"]
    failed = counts["failed"]

    print("=" * 92)
    print("门禁用例 %d: 通过 %d (%d 有输出断言 + %d 仅退出码 + %d 负向契约) / 失败 %d"
          % (len(gate_rows), len(gate_ok),
             sum(1 for r in asserted if r["判定"] == PASS),
             len(weak),
             sum(1 for r in asserted if r["判定"] == NEG_PASS),
             len(failed)))
    print("需人工交互 %d (不计)   冻结用例 %d (不计)   手工用例 %d (其中默认跳过 %d, --manual 可跑)"
          % (len(interactive), len(frozen), len(manual), len(manual_skipped)))
    print("全部判定分布: %s"
          % dict(collections.Counter(r["判定"] for r in rows).most_common()))
    print("总耗时 %.1f 分钟" % (elapsed / 60))

    code = compute_exit_code(rows)
    if not gate_rows:
        if only and selected and not any(is_gate_case(f) for f in selected):
            print("提示: 本次只选了不计分用例(手工/冻结/交互), 无失败")
            code = 0
        else:
            print("警告: 本次没有可计分的门禁用例")
            code = 1
    if integrity.get("restore_failed"):
        print("错误: 仓库临时文件隔离/归还未完成(%d 项), 工作区完整性优先: 退出码 = 2"
              % len(integrity["restore_failed"]))
        for item in integrity["restore_failed"]:
            print("  - %s [%s] %s"
                  % (item.get("rel"), item.get("stage"), item.get("error")))
        print("  原件/本次产物保留在: %s" % run_dir)
        code = 2

    notes = []
    if args.no_clean and needed_temp:
        notes.append("`--no-clean`: 包管理临时路径未隔离(可能污染仓库): %s"
                     % ", ".join(needed_temp))
    elif temp_rels:
        notes.append("仓库临时隔离: %s" % ", ".join(temp_rels))
        notes.append("隔离归还: %d/%d" % (integrity.get("restored", 0),
                                          integrity.get("expected", 0)))
    else:
        notes.append("仓库临时隔离: 无需隔离(所选用例不写包管理临时产物)")
    if integrity.get("restore_failed"):
        notes.append("**隔离/归还失败 %d 项**, 详见控制台; 退出码 2"
                     % len(integrity["restore_failed"]))
    try:
        write_reports(rows, run_dir, compiler, elapsed, mode, jobs,
                      exit_code=code, notes=notes)
    except OSError as exc:
        print("配置错误: 结果报告写入失败: %s" % exc)
        return 2

    print("\n门禁退出码: %d" % code)
    print("结果写入 %s" % os.path.join(run_dir, "_汇总.md"))
    return code


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
