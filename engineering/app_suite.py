#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""构建数据聚合示例，对照独立计算结果检查程序输出和输入文件完整性。"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import time
from collections.abc import Callable
from dataclasses import dataclass, field
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent
APP_DIR = HERE / "cases" / "application"
APP_SOURCE = APP_DIR / "app_sales.at"
DATA_DIR = APP_DIR / "data"
DEFAULT_CC = REPO / "AT-V2.exe"
DEFAULT_TOOL_CC = REPO / "AT-V2.exe"
SEED_DIR = REPO / "seed"
SEED_BUILDER_C = SEED_DIR / "seed_builder.c"
SEED_ATLV1_HEX = SEED_DIR / "atlv1_seed.hex"
SEED_RT_HEX = SEED_DIR / "atl_rt_seed.hex"

COMPILE_TIMEOUT = 180.0
TOOL_TIMEOUT = 180.0
RUN_TIMEOUT = 20.0

GC_STUB_ASM = (
    "section .data\n"
    "global __atl_gc_roots\n"
    "__atl_gc_roots:\n"
    "    dq 0, 0\n"
)

DIGITS_RE = re.compile(r"^[0-9]+$")
I64_MAX = (1 << 63) - 1


class SuiteConfigError(RuntimeError):
    """路径/种子/gcc/输出目录等配置错误 -> 退出码 2。"""


# 数据模型

@dataclass(frozen=True)
class Case:
    id: str
    data: str | Callable[[], bytes] | None  # data/ 下的文件名、临时夹具生成器或无文件
    threshold: str | None     # 第二参数; None 表示不带
    scenario: str             # valid / bad_record / no_data / bad_threshold / usage
    desc: str


BLOCK = 65536


def split_records() -> bytes:
    # 三次切块分别落在首个汉字、金额和 CRLF 内；最后一行无换行。
    data = bytearray()
    for n, (row, split) in enumerate((("华北|10\n", 1), ("west|1234\n", 7),
                                      ("east|1\r\n", 7)), 1):
        padding = n * BLOCK - len(data) - split
        data.extend(b"#" + b"x" * (padding - 2) + b"\n")
        data.extend(row.encode("utf-8"))
    return bytes(data) + "华北|1224".encode("utf-8")


def large_sales() -> bytes:
    return "".join(f"渠道-{i % 32:02d}|{i % 997:03d}\r\n" for i in range(100_000)).encode("utf-8")


CASES: tuple[Case, ...] = (
    Case("sales_a_t100", "sales_a.sales", "100", "valid",
         "区域数据: 阈值100, 重复键聚合后过滤"),
    Case("sales_b_t50", "sales_b.sales", "50", "valid",
         "渠道数据: 阈值50, 重复键/注释/两键过滤"),
    Case("sales_a_t0", "sales_a.sales", "0", "valid",
         "区域数据: 阈值0, 全部键按首次出现顺序"),
    Case("empty_t0", "empty.sales", "0", "valid",
         "仅注释/空行: 零记录摘要"),
    Case("zero_tie", lambda: b"first|0\nsecond|0\nfirst|0", None, "valid",
         "省略阈值, 全零并列时取首个键"),
    Case("decimal", lambda: b"A|010\nB|009\nC|08\n", "0010", "valid",
         "前导零的金额和阈值按十进制解析"),
    Case("i64_max", lambda: b"A|9223372036854775807\nB|0", "9223372036854775807", "valid",
         "金额和阈值均为有符号 64 位整数上限"),
    Case("amount_overflow", lambda: b"A|9223372036854775808\n", "0", "bad_record",
         "单笔金额越界"),
    Case("total_overflow", lambda: b"A|9223372036854775807\nB|1", "0", "bad_record",
         "累计金额越界, 在首笔超额记录处报错"),
    Case("threshold_overflow", "sales_a.sales", "9223372036854775808", "bad_threshold",
         "阈值越界"),
    Case("filtered_all", "sales_a.sales", "9999", "valid",
         "有记录但全部被阈值过滤"),
    Case("exact_block", lambda: b"A|1\n" * (BLOCK // 4), "0", "valid",
         "恰好一整块且以换行结束, 尾部空行只计一次"),
    Case("split_records", split_records, "1", "valid",
         "跨块 UTF-8、金额、CRLF 和无换行末行"),
    Case("large_sales", large_sales, "1553000", "valid",
         "十万条多渠道记录, 跨块累计后过滤"),
    Case("late_error", lambda: b"A|1\n" * (BLOCK // 4) + b"#" + b"x" * (2 * BLOCK)
         + b"\r\nB|3\nbad|abc\nC|?\n", "0", "bad_record",
         "跨多块注释之后的首个非法行, 核对文件绝对行号"),
    Case("zero_bytes", bytes, "0", "no_data", "零字节文件: NO_DATA, 退出2"),
    Case("bad_amount", "bad_amount.sales", "0", "bad_record",
         "金额非纯数字: 报首次非法行号, 退出3"),
    Case("bad_fields", "bad_fields.sales", "0", "bad_record",
         "字段数不是2: 报首次非法行号, 退出3"),
    Case("missing_file", None, None, "no_data",
         "数据文件不存在: NO_DATA, 退出2"),
    Case("bad_threshold", "sales_a.sales", "abc", "bad_threshold",
         "阈值非纯数字: BAD_THRESHOLD, 退出2"),
    Case("no_args", None, None, "usage",
         "无参数: USAGE, 退出2"),
)


@dataclass
class Proc:
    rc: int | None
    out: bytes
    err: bytes
    seconds: float
    timeout: bool = False

    @property
    def stdout(self) -> str:
        return self.out.decode("utf-8", "replace")

    @property
    def stderr(self) -> str:
        return self.err.decode("utf-8", "replace")


@dataclass
class BuildResult:
    ok: bool
    compiler: str = ""
    detail: str = ""
    exe: Path | None = None
    runtime: str = ""
    backend: str = ""
    note: str = ""
    steps: list[dict] = field(default_factory=list)


# 基础工具

def sha256_file(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as fp:
        for chunk in iter(lambda: fp.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def write_bytes(path: Path, data: bytes) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, "wb") as fp:
        fp.write(data)


def write_text(path: Path, text: str) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as fp:
        fp.write(text)


def read_text(path: Path) -> str:
    with open(path, encoding="utf-8", errors="replace") as fp:
        return fp.read()


def is_within(child: Path, parent: Path) -> bool:
    c = os.path.normcase(str(child.resolve()))
    p = os.path.normcase(str(parent.resolve()))
    return c == p or c.startswith(p + os.sep)


def run_proc(cmd: list[str | Path], cwd: Path, timeout: float) -> Proc:
    started = time.time()
    argv = [str(x) for x in cmd]
    try:
        p = subprocess.run(argv, cwd=str(cwd), stdin=subprocess.DEVNULL,
                           stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                           timeout=timeout)
        return Proc(p.returncode, p.stdout, p.stderr, time.time() - started)
    except subprocess.TimeoutExpired as exc:
        out = exc.stdout or b""
        err = exc.stderr or b""
        return Proc(None, out, err, time.time() - started, timeout=True)
    except OSError as exc:
        return Proc(None, b"", str(exc).encode("utf-8", "replace"),
                    time.time() - started)


def diag_text(proc: Proc, limit: int = 500) -> str:
    """编译器诊断摘要: 优先“杂鱼/错误”行, 否则 stderr 末尾。"""
    text = proc.stderr
    lines = [ln.strip() for ln in text.splitlines() if ln.strip()]
    hits = [ln for ln in lines if "杂鱼" in ln or "错误" in ln]
    chosen = hits[-2:] if hits else lines[-2:]
    return " | ".join(chosen)[:limit]


def check_build_step(label: str, proc: Proc, artifact: Path,
                     steps: list[dict]) -> str:
    ok = (not proc.timeout and proc.rc == 0 and artifact.is_file()
          and artifact.stat().st_size > 0)
    steps.append({
        "step": label,
        "rc": proc.rc,
        "timeout": proc.timeout,
        "seconds": round(proc.seconds, 3),
        "bytes": artifact.stat().st_size if artifact.is_file() else 0,
    })
    if not ok:
        if proc.timeout:
            return "%s 超时(>%.0fs)" % (label, COMPILE_TIMEOUT if label == "compile" else TOOL_TIMEOUT)
        if proc.rc is None:
            return "%s 无法启动: %s" % (label, diag_text(proc))
        if proc.rc != 0:
            return "%s 失败(退出 %s): %s" % (label, proc.rc, diag_text(proc))
        return "%s 无有效产物: %s" % (label, artifact)
    return ""


# 应用源/数据快照

def snapshot_inputs(with_seed: bool) -> dict[str, str]:
    paths = [APP_SOURCE]
    paths += sorted(p for p in DATA_DIR.glob("*") if p.is_file())
    if with_seed:
        paths += sorted(p for p in SEED_DIR.glob("*") if p.is_file())
    return {str(p): sha256_file(p) for p in paths}


# Python 独立核算(不 import 被测应用)

def parse_dataset(text: str):
    """返回 (skipped, records, first_bad_line)。

    规则与应用一致: 自定义 .sales 行协议, 每行 "键|金额"(不是 CSV); 按 "\\n"
    切行(保留结尾空元素); strip 后空行/以 # 开头的行为跳过; 其余必须恰好 2 段,
    键非空且金额为 ASCII 纯数字；累计超过非负 i64 上限的第一行非法。
    """
    lines = text.split("\n")
    skipped = 0
    total = 0
    records: list[tuple[str, int]] = []
    for line_no, raw in enumerate(lines, 1):
        row = raw.strip()
        if row == "" or row.startswith("#"):
            skipped += 1
            continue
        parts = row.split("|")
        if len(parts) != 2:
            return skipped, records, line_no
        key = parts[0].strip()
        amount_text = parts[1].strip()
        if not key or not DIGITS_RE.fullmatch(amount_text):
            return skipped, records, line_no
        digits = amount_text.lstrip("0") or "0"
        if len(digits) > 19:
            return skipped, records, line_no
        amount = int(digits, 10)
        total += amount
        if total > I64_MAX:
            return skipped, records, line_no
        records.append((key, amount))
    return skipped, records, None


def summary_lines(skipped: int, records: list[tuple[str, int]],
                  threshold: int) -> list[str]:
    order: list[str] = []
    sums: dict[str, int] = {}
    counts: dict[str, int] = {}
    maximum: dict[str, int] = {}
    for key, value in records:
        if key not in sums:
            order.append(key)
            sums[key] = 0
            counts[key] = 0
            maximum[key] = value
        sums[key] += value
        counts[key] += 1
        if value > maximum[key]:
            maximum[key] = value

    included = [k for k in order if sums[k] >= threshold]
    lines = [
        "APP_SALES_BEGIN",
        "RECORDS=%d" % len(records),
        "SKIPPED=%d" % skipped,
    ]
    for key in included:
        lines.append("KEY=%s|%d|%d|%d" %
                     (key, counts[key], sums[key], maximum[key]))
    if included:
        champion = max(included, key=sums.__getitem__)
        lines.append("TOP=%s|%d" % (champion, sums[champion]))
    else:
        lines.append("TOP=-|0")
    lines.append("FILTERED=%d" % len(included))
    lines.append("TOTAL=%d" % sum(sums[k] for k in included))
    lines.append("APP_SALES_END")
    return lines


def case_input(case: Case) -> bytes | None:
    if callable(case.data):
        return case.data()
    return (DATA_DIR / case.data).read_bytes() if case.data is not None else None


def expected_for(case: Case, data: bytes | None) -> tuple[int, list[str]]:
    """独立的预期退出码/逐行 stdout。"""
    if case.scenario == "usage":
        return 2, ["APP_SALES_ERROR=USAGE"]
    if case.scenario == "no_data":
        return 2, ["APP_SALES_ERROR=NO_DATA"]
    threshold_text = case.threshold if case.threshold is not None else "0"
    digits = threshold_text.lstrip("0") or "0"
    invalid = not DIGITS_RE.fullmatch(threshold_text) or len(digits) > 19 or int(digits) > I64_MAX
    if invalid != (case.scenario == "bad_threshold"):
        raise SuiteConfigError("阈值与场景不匹配: %s" % case.id)
    if invalid:
        return 2, ["APP_SALES_ERROR=BAD_THRESHOLD"]

    assert data is not None
    text = data.decode("utf-8")
    skipped, records, bad = parse_dataset(text)
    if case.scenario == "bad_record":
        if bad is None:
            raise SuiteConfigError("数据 %s 预期含非法记录, 但 Python 核算未找到"
                                   % case.data)
        return 3, ["APP_SALES_ERROR=BAD_RECORD:%d" % bad]
    if case.scenario != "valid":
        raise SuiteConfigError("未知场景: %s" % case.scenario)
    if bad is not None:
        raise SuiteConfigError("合法数据 %s 第 %d 行非法" % (case.data, bad))
    return 0, summary_lines(skipped, records, int(digits, 10))


# 编译/链接目标

def resolve_cc(raw: str | None) -> Path:
    if raw:
        p = Path(raw).expanduser()
        if not p.is_absolute():
            candidate = (REPO / p)
            p = candidate if candidate.exists() else (Path.cwd() / p)
        p = p.resolve()
        if not p.is_file():
            raise SuiteConfigError("找不到 --cc 编译器: %s" % p)
        return p
    if not DEFAULT_CC.is_file():
        raise SuiteConfigError("默认编译器不存在: %s" % DEFAULT_CC)
    return DEFAULT_CC


def build_current(run_dir: Path, cc: Path) -> BuildResult:
    build = run_dir / "atv2" / "build"
    build.mkdir(parents=True, exist_ok=True)
    src = build / "app_sales.at"
    shutil.copy2(APP_SOURCE, src)
    asm = build / "app_sales.asm"
    obj = build / "app_sales.obj"
    exe = build / "app_sales.exe"
    steps: list[dict] = []

    p = run_proc([cc, src.name], build, COMPILE_TIMEOUT)
    write_bytes(asm, p.out)
    err = check_build_step("compile", p, asm, steps)
    if err:
        return BuildResult(False, str(cc), err, None, "", "atv2", "", steps)

    p = run_proc([cc, "-obj", asm.name, "-out=" + obj.name], build, TOOL_TIMEOUT)
    err = check_build_step("assemble", p, obj, steps)
    if err:
        return BuildResult(False, str(cc), err, None, "", "atv2", "", steps)

    # -link 加入编译器相邻的运行时。额外指定根目录旧对象会混用两份 ABI。
    p = run_proc([cc, '-link', obj.name, '-out=' + exe.name], build, TOOL_TIMEOUT)
    err = check_build_step("link", p, exe, steps)
    if err:
        return BuildResult(False, str(cc), err, None, "", "atv2", "", steps)

    return BuildResult(True, str(cc), "", exe, str(cc.with_name('atl_rt.obj')),
                       "atv2 (AT-V2 compile/assemble/link)", "", steps)


def _seed_sha(hex_path: Path) -> str:
    for line in read_text(hex_path).splitlines()[:8]:
        m = re.match(r";\s*sha256:\s*([0-9a-fA-F]{64})", line.strip())
        if m:
            return m.group(1).lower()
    raise SuiteConfigError("种子文件缺少 sha256 头: %s" % hex_path)


def materialize_seed(run_dir: Path, gcc: str) -> tuple[Path, Path]:
    """在 run_dir/seed 下物化旧种子; 返回 (atlv1.exe, atl_rt.obj)。"""
    stage = run_dir / "seed"
    (stage / "seed").mkdir(parents=True, exist_ok=True)
    for src in (SEED_BUILDER_C, SEED_ATLV1_HEX, SEED_RT_HEX):
        shutil.copy2(src, stage / "seed" / src.name)

    builder = stage / "seed_builder.exe"
    p = run_proc([gcc, "-O2", "-o", builder, str(stage / "seed" / "seed_builder.c")],
                 stage, COMPILE_TIMEOUT)
    if p.rc != 0 or not builder.is_file():
        raise SuiteConfigError("gcc 编译 seed_builder 失败: %s" % diag_text(p))

    p = run_proc([builder], stage, COMPILE_TIMEOUT)
    if p.rc != 0:
        raise SuiteConfigError("seed_builder 物化失败: %s" % diag_text(p))

    seed_cc = stage / "atlv1.exe"
    seed_rt = stage / "atl_rt.obj"
    checks = ((SEED_ATLV1_HEX, seed_cc), (SEED_RT_HEX, seed_rt))
    for hex_path, artifact in checks:
        if not artifact.is_file() or artifact.stat().st_size == 0:
            raise SuiteConfigError("种子物化缺少产物: %s" % artifact)
        want = _seed_sha(hex_path)
        got = sha256_file(artifact)
        if want != got:
            raise SuiteConfigError("种子 sha256 不符: %s want=%s got=%s"
                                   % (artifact.name, want, got))
    return seed_cc, seed_rt


def build_seed(run_dir: Path, gcc: str, tool_cc: Path) -> BuildResult:
    seed_cc, seed_rt = materialize_seed(run_dir, gcc)
    build = run_dir / "seed" / "build"
    build.mkdir(parents=True, exist_ok=True)
    src = build / "app_sales.at"
    shutil.copy2(APP_SOURCE, src)
    asm = build / "app_sales.asm"
    obj = build / "app_sales.obj"
    exe = build / "app_sales.exe"
    stub_asm = build / "gc_stub.asm"
    stub_obj = build / "gc_stub.obj"
    write_text(stub_asm, GC_STUB_ASM)
    steps: list[dict] = []

    p = run_proc([seed_cc, src.name], build, COMPILE_TIMEOUT)
    write_bytes(asm, p.out)
    err = check_build_step("seed_compile", p, asm, steps)
    if err:
        return BuildResult(False, str(seed_cc), err, None, str(seed_rt),
                           "seed (old-seed compile)", "", steps)

    p = run_proc([tool_cc, "-obj", asm.name, "-out=" + obj.name], build, TOOL_TIMEOUT)
    err = check_build_step("assemble", p, obj, steps)
    if err:
        return BuildResult(False, str(seed_cc), err, None, str(seed_rt),
                           "seed (old-seed compile)", "", steps)

    p = run_proc([tool_cc, "-obj", stub_asm.name, "-out=" + stub_obj.name],
                 build, TOOL_TIMEOUT)
    err = check_build_step("gc_stub", p, stub_obj, steps)
    if err:
        return BuildResult(False, str(seed_cc), err, None, str(seed_rt),
                           "seed (old-seed compile)", "", steps)

    # -link 自动选择 EXE 相邻运行时。工具也必须复制到旧运行时旁，避免混入新对象。
    old_linker = seed_rt.with_name('link-tool.exe')
    shutil.copy2(tool_cc, old_linker)
    p = run_proc([old_linker, '-link', obj.name, str(stub_obj),
                  '-out=' + exe.name], build, TOOL_TIMEOUT)
    err = check_build_step("link", p, exe, steps)
    if err:
        return BuildResult(False, str(seed_cc), err, None, str(seed_rt),
                           "seed (old-seed compile)", "", steps)

    note = ("旧种子自带 --obj/--al/--link 对本应用 asm 不可用(空 obj; --al/--link "
            "把 __atl_main 当 kernel32 导入, 产物 0xC0000139); 本套件改用 AT-V2 "
            "汇编/链接 + 旧 atl_rt.obj + 空 __atl_gc_roots 桩, 仍使用旧种子编译出的 "
            "asm 与旧运行时 ABI。")
    return BuildResult(True, str(seed_cc), "", exe, str(seed_rt),
                       "seed (old-seed compile -> AT-V2 assemble/link)", note, steps)


# 用例执行

def app_args(case: Case, case_dir: Path) -> list[str]:
    if case.scenario == "usage":
        return []
    if case.scenario == "no_data" and case.data is None:
        return [str(case_dir / "missing.sales")]
    assert case.data is not None
    args = [str(case_dir / "input.sales")]
    if case.threshold is not None:
        args.append(case.threshold)
    return args


def run_case(case: Case, build: BuildResult, run_dir: Path,
             with_seed: bool) -> dict:
    record = {
        "case": case.id,
        "scenario": case.scenario,
        "desc": case.desc,
        "checks": [],
    }

    def check(name: str, ok: bool, detail: str = "") -> None:
        record["checks"].append({"name": name, "ok": bool(ok), "detail": detail})

    try:
        data = case_input(case)
        expect_rc, expect_lines = expected_for(case, data)
    except SuiteConfigError as exc:
        check("python_accounting", False, str(exc))
        record["ok"] = False
        return record

    check("python_accounting", True,
          "Python 独立核算 %d 行, 期望退出码 %d" % (len(expect_lines), expect_rc))

    if not build.ok or build.exe is None:
        check("build", False, build.detail or "构建失败")
        record["ok"] = False
        return record

    case_dir = run_dir / ("seed" if with_seed else "atv2") / "cases" / case.id
    case_dir.mkdir(parents=True, exist_ok=True)
    if data is not None:
        write_bytes(case_dir / "input.sales", data)
        record["input_bytes"] = len(data)
        record["input_sha256"] = hashlib.sha256(data).hexdigest()

    args = app_args(case, case_dir)
    p = run_proc([build.exe] + args, case_dir, RUN_TIMEOUT)
    write_bytes(case_dir / "stdout.txt", p.out)
    write_bytes(case_dir / "stderr.txt", p.err)
    record["args"] = args
    record["rc"] = p.rc
    record["timeout"] = p.timeout
    record["stdout"] = p.stdout
    record["stderr"] = p.stderr

    if p.timeout:
        check("run_timeout", False, "运行超时(>%.0fs)" % RUN_TIMEOUT)
        record["ok"] = False
        return record
    check("run_exit", p.rc == expect_rc,
          "rc=%s, 期望 %s" % (p.rc, expect_rc))
    actual_lines = [ln.rstrip("\r") for ln in p.stdout.splitlines()]
    check("stdout_exact", actual_lines == expect_lines,
          "actual=%r expected=%r" % (actual_lines[:6], expect_lines[:6]))
    check("stderr_empty", p.stderr.strip() == "", p.stderr.strip()[:300])
    if case.scenario == "valid":
        check("no_error_marker",
              not any(ln.startswith("APP_SALES_ERROR=") for ln in actual_lines),
              "合法输入不应出现错误标记")
    record["ok"] = all(c["ok"] for c in record["checks"])
    return record


# CLI / 主流程

def parse_args(argv: list[str] | None = None) -> argparse.Namespace:
    ap = argparse.ArgumentParser(
        prog="app_suite.py",
        description="Atlanage 真实小应用验收(app_sales): Python 独立核算 + 旧种子实测")
    ap.add_argument("--cc", default=None,
                    help="当前编译器(默认 AT-V2.exe; 相对路径先按仓库根解析)")
    ap.add_argument("--tool-cc", default=None,
                    help="seed 模式的汇编/链接工具(默认 AT-V2.exe)")
    ap.add_argument("--out", default=None,
                    help="输出父目录(默认系统 temp; 不允许位于仓库内)")
    ap.add_argument("--seed", action="store_true",
                    help="额外物化并实测旧种子(seed/atlv1_seed.hex; 需要 gcc)")
    ap.add_argument("--list", dest="list_only", action="store_true",
                    help="只列出用例, 不执行")
    return ap.parse_args(argv)


def resolve_out(raw: str | None) -> Path:
    if raw:
        parent = Path(raw).expanduser()
        if not parent.is_absolute():
            parent = (Path.cwd() / parent).resolve()
    else:
        parent = Path(tempfile.gettempdir())
    parent = parent.resolve()
    if is_within(parent, REPO) or parent == REPO.resolve():
        raise SuiteConfigError("--out 不能位于仓库内(避免污染工程数据): %s" % parent)
    if parent.exists() and not parent.is_dir():
        raise SuiteConfigError("--out 不是目录: %s" % parent)
    parent.mkdir(parents=True, exist_ok=True)
    run_dir = parent / ("app-suite-%s-%d" % (
        time.strftime("%Y%m%d_%H%M%S"), os.getpid()))
    n = 1
    candidate = run_dir
    while candidate.exists():
        n += 1
        candidate = Path(str(run_dir) + "_%d" % n)
    candidate.mkdir(parents=True)
    return candidate


def main(argv: list[str] | None = None) -> int:
    args = parse_args(argv)

    if args.list_only:
        print("应用: %s" % APP_SOURCE)
        print("用例(%d):" % len(CASES))
        for case in CASES:
            print("  %-16s %-12s data=%-14s threshold=%-4s %s" %
                  (case.id, case.scenario, "generated" if callable(case.data) else case.data or "-",
                   case.threshold or "-", case.desc))
        return 0

    for path in (APP_SOURCE, DATA_DIR):
        if not path.exists():
            print("配置错误: 缺少 %s" % path, file=sys.stderr)
            return 2
    for case in CASES:
        if isinstance(case.data, str) and not (DATA_DIR / case.data).is_file():
            print("配置错误: 用例 %s 缺少数据 %s"
                  % (case.id, DATA_DIR / case.data), file=sys.stderr)
            return 2

    gcc = None
    if args.seed:
        gcc = shutil.which("gcc")
        if not gcc:
            print("配置错误: --seed 需要 gcc 来在临时目录物化旧种子",
                  file=sys.stderr)
            return 2
        for path in (SEED_BUILDER_C, SEED_ATLV1_HEX, SEED_RT_HEX):
            if not path.is_file():
                print("配置错误: 缺少种子文件 %s" % path, file=sys.stderr)
                return 2

    try:
        run_dir = resolve_out(args.out)
        current_cc = resolve_cc(args.cc)
        if not current_cc.with_name('atl_rt.obj').is_file():
            raise SuiteConfigError('编译器旁缺少应用运行时: %s' % current_cc.with_name('atl_rt.obj'))
        tool_cc = resolve_cc(args.tool_cc) if args.tool_cc else DEFAULT_TOOL_CC
        if args.seed and not tool_cc.is_file():
            raise SuiteConfigError("seed 模式的 --tool-cc 不存在: %s" % tool_cc)
    except (SuiteConfigError, OSError) as exc:
        print("配置错误: %s" % exc, file=sys.stderr)
        return 2

    before = snapshot_inputs(args.seed)
    print("Atlanage 应用验收: %s" % APP_SOURCE.name)
    print("运行目录: %s" % run_dir)
    print("当前编译器: %s" % current_cc)
    print("Python 独立核算: 开(逐行重算 .sales 聚合结果)")
    if args.seed:
        print("旧种子: %s (gcc=%s)" % (SEED_ATLV1_HEX.name, gcc))
    print("=" * 90)

    targets: list[tuple[str, BuildResult]] = []
    try:
        b = build_current(run_dir, current_cc)
    except (SuiteConfigError, OSError) as exc:
        print("配置错误: 当前编译器构建失败: %s" % exc, file=sys.stderr)
        return 2
    targets.append(("atv2", b))
    print("[atv2] 构建%s: %s" %
          ("成功" if b.ok else "失败", b.exe if b.ok else b.detail))

    if args.seed:
        try:
            b = build_seed(run_dir, gcc, tool_cc)
        except (SuiteConfigError, OSError) as exc:
            print("配置错误: 旧种子构建失败: %s" % exc, file=sys.stderr)
            return 2
        targets.append(("seed", b))
        print("[seed] 构建%s: %s" %
              ("成功" if b.ok else "失败", b.exe if b.ok else b.detail))
        if b.ok and b.note:
            print("[seed] 说明: %s" % b.note)

    all_ok = True
    results = []
    for label, build in targets:
        print("-" * 90)
        print("[%s] %s" % (label, build.backend or "-"))
        for case in CASES:
            rec = run_case(case, build, run_dir, label == "seed")
            rec["target"] = label
            rec["build"] = {
                "ok": build.ok,
                "compiler": build.compiler,
                "runtime": build.runtime,
                "backend": build.backend,
                "steps": build.steps,
            }
            results.append(rec)
            status = "OK  " if rec.get("ok") else "FAIL"
            print("%s %-16s rc=%-4s %s" %
                  (status, case.id, rec.get("rc"),
                   case.desc if rec.get("ok") else
                   "; ".join(c["detail"] for c in rec.get("checks", [])
                             if not c["ok"])[:180]))
            all_ok = all_ok and bool(rec.get("ok"))

    # 比较运行前后的输入文件摘要。
    after = snapshot_inputs(args.seed)
    changed = sorted(set(before) | set(after))
    changed = [p for p in changed if before.get(p) != after.get(p)]
    if changed:
        print("错误: 仓库输入文件在运行期间被修改: %s" % changed, file=sys.stderr)
        integrity_ok = False
    else:
        integrity_ok = True
        print("-" * 90)
        print("仓库输入完整性: OK (%d 个文件 SHA-256 未变)" % len(before))

    total = len(results)
    passed = sum(1 for r in results if r.get("ok"))
    summary = {
        "app": str(APP_SOURCE),
        "run_dir": str(run_dir),
        "seed": bool(args.seed),
        "python_accounting": True,
        "total": total,
        "passed": passed,
        "failed": total - passed,
        "integrity_ok": integrity_ok,
        "targets": {
            label: {
                "ok": build.ok,
                "compiler": build.compiler,
                "runtime": build.runtime,
                "backend": build.backend,
                "note": build.note,
                "steps": build.steps,
            } for label, build in targets
        },
        "cases": results,
    }
    write_text(run_dir / "result.json",
               json.dumps(summary, ensure_ascii=False, indent=2) + "\n")

    print("=" * 90)
    print("结果: %d/%d 通过, %d 失败 (目标 %d 个)" %
          (passed, total, total - passed, len(targets)))
    print("result.json: %s" % (run_dir / "result.json"))
    if not integrity_ok:
        return 2
    return 0 if all_ok else 1


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except (SuiteConfigError, OSError) as exc:
        print("配置错误: %s" % exc, file=sys.stderr)
        sys.exit(2)
