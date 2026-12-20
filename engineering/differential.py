#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""对比编译器在同一组输入上的诊断、输出和退出码。"""

import argparse
import hashlib
import json
import os
import re
import subprocess
import sys
import tempfile
import time
import traceback
from dataclasses import dataclass, field
from datetime import datetime, timezone
from pathlib import Path

# 路径与常量
HERE = Path(__file__).resolve().parent
REPO = HERE.parent
DEFAULT_CC = REPO / "AT-V2.exe"
DEFAULT_SEED = 20261213
DEFAULT_OUT = Path(tempfile.gettempdir()) / "atlanage-differential"
COMPILE_TIMEOUT = 120.0
RUN_TIMEOUT = 20.0
TEXT_LIMIT = 5000
GROUPS = 3
TARGET_FUNCTION = "irf_branch_g0"

IR_HEADER_MARK = "; ---- IR 发射:"
IR_OPT_RE = re.compile(r"(?:^|[\s,(])opt=(\d+)")
IR_INREG_RE = re.compile(r"(?:^|[\s,(])入寄存器=(\d+)")
TEXT_HEADER_RE = re.compile(r"^;\s*=====\s*func\s+([^\s]+)")
SSA_OK_RE = re.compile(r"\[ir-ssa-check\]\s+OK\s+函数=([^\s]+)")
SSA_BAD_MARK = "[ir-ssa-check] 未定义"


# 确定性 RNG（splitmix64；跨 Python 版本稳定）
_MASK64 = (1 << 64) - 1


class Rng:
    def __init__(self, seed: int):
        self.state = (int(seed) ^ 0x9E3779B97F4A7C15) & _MASK64

    def next_u64(self) -> int:
        self.state = (self.state + 0x9E3779B97F4A7C15) & _MASK64
        z = self.state
        z = ((z ^ (z >> 30)) * 0xBF58476D1CE4E5B9) & _MASK64
        z = ((z ^ (z >> 27)) * 0x94D049BB133111EB) & _MASK64
        return (z ^ (z >> 31)) & _MASK64

    def randint(self, low: int, high: int) -> int:
        if high < low:
            raise ValueError("randint: high < low")
        return low + self.next_u64() % (high - low + 1)


# 生成程序与独立预期
@dataclass(frozen=True)
class Group:
    index: int
    threshold: int
    pos_mul: int
    pos_add: int
    neg_mul: int
    neg_add: int
    loop_seed: int
    loop_n: int
    loop_mul: int
    loop_add: int
    mix_mul: int
    mix_x: int
    mix_y: int
    side_add: int
    side_x: int
    branch_inputs: tuple[int, ...]


@dataclass(frozen=True)
class Program:
    seed: int
    source: str
    expected: tuple[str, ...]
    groups: tuple[Group, ...]
    target: str

    @property
    def source_sha256(self) -> str:
        return hashlib.sha256(self.source.encode("utf-8")).hexdigest()


def _branch(g: Group, x: int) -> int:
    if x > g.threshold:
        return x * g.pos_mul + g.pos_add
    return (0 - x) * g.neg_mul + g.neg_add


def _loop_value(g: Group) -> int:
    value = g.loop_seed
    i = 0
    while i < g.loop_n:
        value += i
        i += 1
    return value * g.loop_mul + g.loop_add


def _mix_value(g: Group) -> int:
    value = (g.mix_x + g.mix_y) * g.mix_mul - g.mix_x * g.mix_y
    if value < 0:
        value = 0 - value
    return value


def _callloop_value(g: Group) -> int:
    """循环里既有分支又调用 irf_branch_gN：调用/循环/分支交叉覆盖。"""
    value = 0
    for i in range(g.loop_n):
        if i > 1:
            value += _branch(g, i)
        else:
            value += i
    return value


def _side_value(g: Group) -> int:
    return g.side_x + g.side_add


def expected_lines(groups: tuple[Group, ...]) -> tuple[str, ...]:
    lines: list[str] = []
    for g in groups:
        for index, x in enumerate(g.branch_inputs):
            lines.append("G%d_B%d=%d" % (g.index, index, _branch(g, x)))
        lines.append("G%d_L=%d" % (g.index, _loop_value(g)))
        lines.append("G%d_C=%d" % (g.index, _callloop_value(g)))
        lines.append("G%d_M=%d" % (g.index, _mix_value(g)))
        lines.append("SIDE%d=%d" % (g.index, g.side_x))
        lines.append("G%d_S=%d" % (g.index, _side_value(g)))
    return tuple(lines)


def _render_source(groups: tuple[Group, ...]) -> str:
    parts: list[str] = []
    for g in groups:
        i = g.index
        parts.append(
            "声明 irf_branch_g%d(x){\n"
            "    如果(x > %d){ 返回值 x * %d + %d; }\n"
            "    否则 { 返回值 (0 - x) * %d + %d; };\n"
            "};" % (i, g.threshold, g.pos_mul, g.pos_add,
                       g.neg_mul, g.neg_add))
        # 单参数 + 简单累加：当前 IR 下降支持的循环形状。
        parts.append(
            "声明 irf_loop_g%d(n){\n"
            "    设 s = %d;\n"
            "    设 i = 0;\n"
            "    假如(i < n){ s = s + i; i = i + 1; };\n"
            "    返回值 s;\n"
            "};" % (i, g.loop_seed))
        # 交叉覆盖：循环体内既有分支，也调用 irf_branch_gN（调用/循环/分支）。
        parts.append(
            "声明 irf_callloop_g%d(n){\n"
            "    设 s = 0;\n"
            "    设 i = 0;\n"
            "    假如(i < n){\n"
            "        如果(i > 1){ s = s + irf_branch_g%d(i); }\n"
            "        否则 { s = s + i; };\n"
            "        i = i + 1;\n"
            "    };\n"
            "    返回值 s;\n"
            "};" % (i, i))
        parts.append(
            "声明 irf_mix_g%d(x, y){\n"
            "    设 r = (x + y) * %d - x * y;\n"
            "    如果(r < 0){ r = 0 - r; };\n"
            "    返回值 r;\n"
            "};" % (i, g.mix_mul))
        # 副作用：函数内打印，随后主流程再打印返回值。
        parts.append(
            "声明 irf_side_g%d(x){\n"
            '    打印("SIDE%d=" + x);\n'
            "    返回值 x + %d;\n"
            "};" % (i, i, g.side_add))

    parts.append("声明 主流程(){")
    for g in groups:
        i = g.index
        for index, x in enumerate(g.branch_inputs):
            parts.append(
                '    打印("G%d_B%d=" + irf_branch_g%d(%d));'
                % (i, index, i, x))
        parts.append(
            '    打印("G%d_L=" + (irf_loop_g%d(%d) * %d + %d));'
            % (i, i, g.loop_n, g.loop_mul, g.loop_add))
        parts.append(
            '    打印("G%d_C=" + irf_callloop_g%d(%d));'
            % (i, i, g.loop_n))
        parts.append(
            '    打印("G%d_M=" + irf_mix_g%d(%d, %d));'
            % (i, i, g.mix_x, g.mix_y))
        parts.append(
            '    打印("G%d_S=" + irf_side_g%d(%d));'
            % (i, i, g.side_x))
    parts.append("    返回值 0;")
    parts.append("};")
    parts.append("主流程();")
    return "\n".join(parts) + "\n"


def generate(seed: int) -> Program:
    """同一个 seed 永远生成同一源码和同一 Python 预期值。"""
    rng = Rng(seed)
    groups: list[Group] = []
    for index in range(GROUPS):
        threshold = rng.randint(2, 5)
        pos_mul = rng.randint(1, 3)
        pos_add = rng.randint(1, 9)
        neg_mul = rng.randint(1, 3)
        neg_add = rng.randint(1, 9)
        loop_seed = rng.randint(0, 5)
        loop_n = rng.randint(3, 7)
        loop_mul = rng.randint(2, 4)
        loop_add = rng.randint(0, 9)
        mix_mul = rng.randint(2, 5)
        mix_x = rng.randint(1, 6)
        mix_y = rng.randint(1, 6)
        side_add = rng.randint(1, 9)
        side_x = rng.randint(0, 6)
        # 三个输入覆盖 假分支 / 零 / 真分支；运算有界。
        branch_inputs = (
            -rng.randint(1, 4),
            0,
            threshold + rng.randint(1, 3),
        )
        groups.append(Group(
            index=index,
            threshold=threshold,
            pos_mul=pos_mul, pos_add=pos_add,
            neg_mul=neg_mul, neg_add=neg_add,
            loop_seed=loop_seed, loop_n=loop_n,
            loop_mul=loop_mul, loop_add=loop_add,
            mix_mul=mix_mul, mix_x=mix_x, mix_y=mix_y,
            side_add=side_add, side_x=side_x,
            branch_inputs=branch_inputs,
        ))
    frozen = tuple(groups)
    return Program(
        seed=int(seed),
        source=_render_source(frozen),
        expected=expected_lines(frozen),
        groups=frozen,
        target=TARGET_FUNCTION,
    )


# 挡位
@dataclass(frozen=True)
class Variant:
    id: str
    flags: tuple[str, ...]
    require_ir: bool = False
    require_ssa_check: bool = False
    require_text_target: bool = False
    require_stack_slots: bool = False


def variants(target: str = TARGET_FUNCTION) -> tuple[Variant, ...]:
    """精确旗标变体 + 强制 IR 变体（解释见模块 docstring）。"""
    return (
        Variant("default", ()),
        Variant("O0_Flash0", ("-O0", "-Flash=0")),
        Variant("Flash1", ("-Flash=1",)),
        Variant("Flash3", ("-Flash=3",)),
        Variant("Pro", ("-pro",)),
        Variant("IR_ssa", ("-Flash=0", "-ir-ssa"), require_ir=True),
        Variant("IR_ssa_forced", ("-nofastfn", "-ir-ssa"),
                require_ir=True),
        Variant("IR_ssa_slot", ("-Flash=0", "-ir-ssa-slot"),
                require_ir=True, require_stack_slots=True),
        Variant("IR_ssa_slot_forced", ("-nofastfn", "-ir-ssa-slot"),
                require_ir=True, require_stack_slots=True),
        Variant("IR_ssa_check", ("-Flash=0", "-ir-ssa-check"),
                require_ir=True, require_ssa_check=True),
        Variant("IR_ssa_check_forced", ("-nofastfn", "-ir-ssa-check"),
                require_ir=True, require_ssa_check=True),
        Variant("Textfn", ("-nofastfn", "-textfn=" + target),
                require_ir=True, require_text_target=True),
    )


def parse_assembly(asm: str) -> tuple[list[str], set[str]]:
    """返回 (IR 发射注释列表, text 函数头集合)。"""
    ir_headers: list[str] = []
    text_headers: set[str] = set()
    for raw in (asm or "").splitlines():
        line = raw.strip()
        if IR_HEADER_MARK in line:
            ir_headers.append(line)
        match = TEXT_HEADER_RE.match(line)
        if match:
            text_headers.add(match.group(1))
    return ir_headers, text_headers


def parse_ir_header_fields(header: str) -> dict:
    """从 IR 头发注释里提取 opt / 入寄存器（缺失为 None）。"""
    opt_match = IR_OPT_RE.search(header or "")
    reg_match = IR_INREG_RE.search(header or "")
    return {
        "opt": int(opt_match.group(1)) if opt_match else None,
        "in_regs": int(reg_match.group(1)) if reg_match else None,
    }


def parse_ssa_check(stderr: str) -> tuple[list[str], bool]:
    """返回 (SSA check 通过函数名, 是否有未定义 use 错误)。"""
    ok: list[str] = []
    bad = False
    for raw in (stderr or "").splitlines():
        line = raw.strip()
        match = SSA_OK_RE.search(line)
        if match:
            ok.append(match.group(1))
        if SSA_BAD_MARK in line:
            bad = True
    return ok, bad


def _decode(data) -> str:
    if not data:
        return ""
    if isinstance(data, str):
        return data
    return data.decode("utf-8", "replace")


def _lines(text: str) -> list[str]:
    norm = (text or "").replace("\r\n", "\n").replace("\r", "\n")
    rows = norm.split("\n")
    if rows and rows[-1] == "":
        rows.pop()
    return [row.rstrip() for row in rows]


def _clip(text: str, limit: int = TEXT_LIMIT) -> str:
    text = text or ""
    if len(text) <= limit:
        return text
    head = limit // 4
    tail = limit - head
    return "%s\n...<截断 %d 字符>...\n%s" % (
        text[:head], len(text) - limit, text[-tail:])


# 运行
@dataclass
class Observation:
    variant: Variant
    compile_cmd: list[str] = field(default_factory=list)
    run_cmd: list[str] = field(default_factory=list)
    compile_rc: object = None
    compile_timed_out: bool = False
    compile_stdout: str = ""
    compile_stderr: str = ""
    exe_path: str = ""
    exe_exists: bool = False
    run_rc: object = None
    run_timed_out: bool = False
    run_stdout: str = ""
    run_stderr: str = ""
    actual_lines: list[str] = field(default_factory=list)
    ir_headers: list[str] = field(default_factory=list)
    text_headers: set[str] = field(default_factory=set)
    ssa_ok: list[str] = field(default_factory=list)
    ssa_bad: bool = False
    checks: list[dict] = field(default_factory=list)


def _run_proc(cmd: list[str], cwd: Path, timeout: float):
    started = time.monotonic()
    try:
        proc = subprocess.run(
            [str(x) for x in cmd],
            cwd=str(cwd),
            stdin=subprocess.DEVNULL,
            stdout=subprocess.PIPE,
            stderr=subprocess.PIPE,
            timeout=timeout,
        )
        return (proc.returncode, _decode(proc.stdout), _decode(proc.stderr),
                False)
    except subprocess.TimeoutExpired as exc:
        return (None, _decode(exc.stdout), _decode(exc.stderr), True)
    except OSError as exc:
        return (-1, "", "无法启动子进程: %s" % exc, False)


def run_variant(program: Program, variant: Variant, source: Path,
                cc: Path, case_dir: Path, compile_timeout: float,
                run_timeout: float, runner=None) -> Observation:
    runner = runner or _run_proc
    case_dir.mkdir(parents=True, exist_ok=True)
    safe_id = re.sub(r"[^A-Za-z0-9_.-]+", "_", variant.id)
    exe = (case_dir / (safe_id + ".exe")).resolve()
    try:
        if exe.exists():
            exe.unlink()
    except OSError:
        pass
    cmd = [str(cc), "-exe", str(source), "-out=" + str(exe), "-dumpasm"]
    cmd.extend(variant.flags)
    rc, stdout, stderr, timed = runner(cmd, case_dir, compile_timeout)
    try:
        exe_exists = exe.is_file() and exe.stat().st_size > 0
    except OSError:
        exe_exists = False
    obs = Observation(
        variant=variant,
        compile_cmd=cmd,
        compile_rc=rc,
        compile_timed_out=timed,
        compile_stdout=stdout,
        compile_stderr=stderr,
        exe_path=str(exe),
        exe_exists=exe_exists,
    )
    obs.ir_headers, obs.text_headers = parse_assembly(stdout)
    obs.ssa_ok, obs.ssa_bad = parse_ssa_check(stderr)

    if obs.compile_rc == 0 and obs.exe_exists:
        run_cmd = [str(exe)]
        obs.run_cmd = run_cmd
        rrc, rout, rerr, rtimed = runner(run_cmd, case_dir, run_timeout)
        obs.run_rc = rrc
        obs.run_timed_out = rtimed
        obs.run_stdout = rout
        obs.run_stderr = rerr
        obs.actual_lines = _lines(rout)
    return obs


def _check(checks: list[dict], name: str, ok: bool, detail: str = "") -> None:
    checks.append({"name": name, "ok": bool(ok), "detail": detail})


def judge_variant(program: Program, variant: Variant, obs: Observation,
                  baseline_target_text: bool | None = None) -> list[dict]:
    """判定一个挡位。"""
    checks: list[dict] = []
    compile_ok = (not obs.compile_timed_out and obs.compile_rc == 0)
    _check(checks, "编译退出0", compile_ok,
           "timeout" if obs.compile_timed_out
           else "rc=%s stderr=%s" % (obs.compile_rc,
                                     _clip(obs.compile_stderr, 1200)))
    _check(checks, "产物存在且非空", obs.exe_exists,
           "" if obs.exe_exists else "exe=%s" % obs.exe_path)

    run_ok = (compile_ok and obs.exe_exists and not obs.run_timed_out
              and obs.run_rc == 0)
    _check(checks, "运行退出0", run_ok,
           "timeout" if obs.run_timed_out
           else "rc=%s stderr=%s" % (obs.run_rc,
                                     _clip(obs.run_stderr, 1200)))

    expected_ok = tuple(obs.actual_lines) == tuple(program.expected)
    _check(checks, "独立预期匹配", expected_ok,
           "" if expected_ok else
           "期望=%r 实际=%r" % (list(program.expected),
                                list(obs.actual_lines)))

    if variant.require_ir:
        _check(checks, "IR 命中", bool(obs.ir_headers),
               "" if obs.ir_headers else "汇编里没有 %r" % IR_HEADER_MARK)
        if not variant.require_text_target:
            target_text = program.target in obs.text_headers
            _check(checks, "IR 目标未走 text", not target_text,
                   "" if not target_text else
                   "目标 %s 仍是 text 头" % program.target)

    if variant.require_stack_slots:
        fields = [parse_ir_header_fields(h) for h in obs.ir_headers]
        opt_ok = bool(fields) and all(f["opt"] == 0 for f in fields)
        reg_ok = bool(fields) and all(f["in_regs"] == 0 for f in fields)
        _check(checks, "全栈槽 opt=0", opt_ok,
               "" if opt_ok else "IR 头字段=%r" % fields)
        _check(checks, "全栈槽 入寄存器=0", reg_ok,
               "" if reg_ok else "IR 头字段=%r" % fields)

    if variant.require_ssa_check:
        check_ok = (program.target in obs.ssa_ok) and not obs.ssa_bad
        _check(checks, "SSA 自检通过", check_ok,
               "" if check_ok else
               "ok_funcs=%r bad=%s target=%s stderr=%s"
               % (obs.ssa_ok, obs.ssa_bad, program.target,
                  _clip(obs.compile_stderr, 1200)))

    if variant.require_text_target:
        target_text = program.target in obs.text_headers
        _check(checks, "textfn 目标走 text", target_text,
               "" if target_text else
               "text_headers=%r target=%s"
               % (sorted(obs.text_headers), program.target))
        if baseline_target_text is None:
            _check(checks, "IR 基线可用", False, "缺少 IR_ssa_forced 观测")
        else:
            _check(checks, "IR 基线目标未走 text", not baseline_target_text,
                   "" if not baseline_target_text else
                   "IR_ssa_forced 里 %s 也是 text 头" % program.target)
    return checks


# 配置 / 输出目录
class ConfigError(Exception):
    pass


def resolve_cc(raw: str | None) -> Path:
    env_raw = os.environ.get("ATL_TEST_CC") or ""
    chosen = raw or env_raw
    if chosen:
        path = Path(chosen).expanduser()
        if not path.is_absolute():
            cwd_path = (Path.cwd() / path).resolve()
            repo_path = (REPO / path).resolve()
            path = cwd_path if cwd_path.exists() else repo_path
        path = path.resolve()
    else:
        path = DEFAULT_CC.resolve()
    if not path.is_file():
        raise ConfigError("找不到 --cc 编译器: %s" % path)
    try:
        if path.stat().st_size <= 0:
            raise ConfigError("--cc 编译器为空/残缺: %s" % path)
    except OSError as exc:
        raise ConfigError("无法读取 --cc 编译器 %s: %s" % (path, exc))
    return path


def _inside(child: Path, parent: Path) -> bool:
    try:
        child.resolve().relative_to(parent.resolve())
        return True
    except ValueError:
        return False


def resolve_out_parent(raw: str | None) -> Path:
    parent = (Path(raw).expanduser().resolve() if raw
              else DEFAULT_OUT.resolve())
    if _inside(parent, REPO):
        raise ConfigError(
            "拒绝把差分产物写进仓库工作目录: %s\n"
            "（本工具只应写系统临时目录/仓库外路径；请改 --out）" % parent)
    try:
        parent.mkdir(parents=True, exist_ok=True)
    except OSError as exc:
        raise ConfigError("无法创建 --out 父目录 %s: %s" % (parent, exc))
    return parent


def make_run_dir(parent: Path, seed: int) -> Path:
    parent = Path(parent)
    parent.mkdir(parents=True, exist_ok=True)
    stamp = datetime.now().strftime("%Y%m%d-%H%M%S")
    base = "diff-%s-%d-%d" % (stamp, os.getpid(), int(seed))
    candidate = parent / base
    n = 1
    while candidate.exists():
        candidate = parent / ("%s-%d" % (base, n))
        n += 1
    candidate.mkdir(parents=True)
    return candidate


# JSON / 报告
def _json_print(payload: dict) -> None:
    text = json.dumps(payload, ensure_ascii=False, indent=2)
    try:
        sys.stdout.reconfigure(encoding="utf-8")
    except (AttributeError, ValueError):
        pass
    print(text)


def _sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as fp:
        for chunk in iter(lambda: fp.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _tail(text: str, limit: int = 2000) -> str:
    text = text or ""
    return text[-limit:] if len(text) > limit else text


def _variant_record(program: Program, obs: Observation, checks: list[dict],
                    cross_match: bool | None) -> dict:
    return {
        "id": obs.variant.id,
        "flags": list(obs.variant.flags),
        "require_ir": obs.variant.require_ir,
        "require_ssa_check": obs.variant.require_ssa_check,
        "require_text_target": obs.variant.require_text_target,
        "compile_cmd": obs.compile_cmd,
        "run_cmd": obs.run_cmd,
        "compile_rc": obs.compile_rc,
        "compile_timed_out": obs.compile_timed_out,
        "exe_path": obs.exe_path,
        "exe_exists": obs.exe_exists,
        "run_rc": obs.run_rc,
        "run_timed_out": obs.run_timed_out,
        "actual_lines": list(obs.actual_lines),
        "expected_match": tuple(obs.actual_lines) == tuple(program.expected),
        "cross_match": cross_match,
        "ir_headers": list(obs.ir_headers),
        "ir_header_fields": [parse_ir_header_fields(h)
                             for h in obs.ir_headers],
        "text_headers": sorted(obs.text_headers),
        "ssa_ok": list(obs.ssa_ok),
        "ssa_bad": obs.ssa_bad,
        "checks": checks,
        "compile_stderr": _tail(obs.compile_stderr),
        "run_stderr": _tail(obs.run_stderr),
    }


def _failure_records(records: list[dict]) -> list[dict]:
    failures: list[dict] = []
    for rec in records:
        for chk in rec["checks"]:
            if not chk["ok"]:
                failures.append({
                    "variant": rec["id"],
                    "flags": rec["flags"],
                    "check": chk["name"],
                    "detail": chk["detail"],
                    "compile_cmd": rec["compile_cmd"],
                    "run_cmd": rec["run_cmd"],
                    "actual_lines": rec["actual_lines"],
                })
    return failures


def _make_repro(program: Program, cc: Path, source: Path, run_dir: Path,
                failures: list[dict]) -> dict:
    first = failures[0] if failures else {}
    return {
        "seed": program.seed,
        "cc": str(cc),
        "source": str(source),
        "source_sha256": program.source_sha256,
        "run_dir": str(run_dir),
        "variant": first.get("variant"),
        "flags": first.get("flags", []),
        "compile_cmd": first.get("compile_cmd", []),
        "run_cmd": first.get("run_cmd", []),
        "expected": list(program.expected),
        "actual": first.get("actual_lines", []),
        "hint": "用同一 --seed 重跑；源码保留在 run 目录（失败不删除）。",
    }


# 主流程
def _print_list(program: Program, specs: tuple[Variant, ...]) -> None:
    print("seed=%d target=%s groups=%d variants=%d"
          % (program.seed, program.target, len(program.groups), len(specs)))
    print("expected lines: %d" % len(program.expected))
    print("variants:")
    for spec in specs:
        need = []
        if spec.require_ir:
            need.append("ir")
        if spec.require_ssa_check:
            need.append("ssa-check")
        if spec.require_text_target:
            need.append("text-target")
        if spec.require_stack_slots:
            need.append("stack-slot")
        print("  %-20s %-45s %s"
              % (spec.id, " ".join(spec.flags) or "(default)",
                 ",".join(need)))
    print("groups:")
    for g in program.groups:
        print("  g%d threshold=%d loop_n=%d branch_inputs=%r"
              % (g.index, g.threshold, g.loop_n, list(g.branch_inputs)))


def main(argv: list[str] | None = None) -> int:
    try:
        sys.stdout.reconfigure(encoding="utf-8")
        sys.stderr.reconfigure(encoding="utf-8")
    except (AttributeError, ValueError):
        pass

    parser = argparse.ArgumentParser(
        prog="differential.py",
        description="固定种子的优化差分器（Python 独立预期 + IR 证据 + JSON）")
    parser.add_argument("--cc", default=None,
                        help="候选编译器（默认仓库根 AT-V2.exe；也读 ATL_TEST_CC）")
    parser.add_argument("--out", default=None,
                        help="输出父目录（默认系统临时目录；拒绝仓库内）")
    parser.add_argument("--seed", type=int, default=DEFAULT_SEED,
                        help="固定种子（默认 %d）" % DEFAULT_SEED)
    parser.add_argument("--list", action="store_true",
                        help="只打印生成组/挡位，不编译")
    parser.add_argument("--compile-timeout", type=float,
                        default=COMPILE_TIMEOUT)
    parser.add_argument("--run-timeout", type=float, default=RUN_TIMEOUT)
    parser.add_argument("--quiet", action="store_true",
                        help="不在 stderr 打进度")
    args = parser.parse_args(argv)

    try:
        program = generate(args.seed)
        specs = variants(program.target)
        if args.list:
            _print_list(program, specs)
            return 0
        if args.compile_timeout <= 0 or args.run_timeout <= 0:
            raise ConfigError("超时必须大于 0")
        cc = resolve_cc(args.cc)
        parent = resolve_out_parent(args.out)
    except ConfigError as exc:
        _json_print({"suite": "differential", "ok": False,
                     "error": str(exc)})
        return 2

    try:
        run_dir = make_run_dir(parent, program.seed)
        source = run_dir / "generated.at"
        source.write_text(program.source, encoding="utf-8", newline="\n")
    except OSError as exc:
        _json_print({"suite": "differential", "ok": False,
                     "error": "无法创建隔离运行目录/源码: %s" % exc})
        return 2
    started_at = datetime.now(timezone.utc).isoformat()
    t0 = time.monotonic()

    if not args.quiet:
        print("[differential] seed=%d target=%s groups=%d variants=%d"
              % (program.seed, program.target, len(program.groups), len(specs)),
              file=sys.stderr, flush=True)
        print("[differential] out=%s" % run_dir, file=sys.stderr, flush=True)

    observations: dict[str, Observation] = {}
    for spec in specs:
        if not args.quiet:
            print("[differential] RUN %s %s"
                  % (spec.id, " ".join(spec.flags) or "(default)"),
                  file=sys.stderr, flush=True)
        try:
            obs = run_variant(
                program, spec, source, cc, run_dir / spec.id,
                args.compile_timeout, args.run_timeout)
        except Exception:
            # 测试驱动异常计入失败结果。
            obs = Observation(variant=spec)
            obs.compile_stderr = "驱动异常:\n" + traceback.format_exc()
        observations[spec.id] = obs

    baseline_target_text = None
    baseline = observations.get("IR_ssa_forced")
    if (baseline is not None and baseline.compile_rc == 0
            and baseline.exe_exists and baseline.ir_headers):
        baseline_target_text = program.target in baseline.text_headers

    records: list[dict] = []
    failures: list[dict] = []
    baseline_lines = None
    default_obs = observations.get("default")
    if default_obs is not None and default_obs.actual_lines:
        baseline_lines = list(default_obs.actual_lines)

    for spec in specs:
        obs = observations[spec.id]
        checks = judge_variant(program, spec, obs, baseline_target_text)
        obs.checks = checks
        cross_match = (baseline_lines is not None
                       and list(obs.actual_lines) == baseline_lines)
        rec = _variant_record(program, obs, checks, cross_match)
        records.append(rec)

    cross_ok = all(rec["cross_match"] for rec in records) \
        if records else False
    if not cross_ok:
        detail = ", ".join("%s=%s" % (rec["id"], rec["cross_match"])
                           for rec in records)
        failures.append({
            "variant": "*",
            "flags": [],
            "check": "跨挡位输出一致",
            "detail": detail,
            "compile_cmd": [],
            "run_cmd": [],
            "actual_lines": [],
        })

    failures = _failure_records(records) + failures
    ir_hits = sum(len(r["ir_headers"]) for r in records)
    ssa_ok_total = sum(len(r["ssa_ok"]) for r in records)
    textfn = next((r for r in records if r["id"] == "Textfn"), None)
    slot_records = [r for r in records if "IR_ssa_slot" in r["id"]]
    slot_checks = [c for r in slot_records for c in r["checks"]
                   if c["name"].startswith("全栈槽")]
    evidence = {
        "ir_hits_total": ir_hits,
        "ssa_ok_total": ssa_ok_total,
        "ssa_check_ok": bool(ssa_ok_total),
        "ir_variants_with_hits": [r["id"] for r in records
                                  if r["ir_headers"]],
        "ir_baseline_target_text": baseline_target_text,
        "textfn_target_text": (program.target in textfn["text_headers"]
                               if textfn else None),
        "textfn_target": program.target,
        "slot_header_fields": {r["id"]: r["ir_header_fields"]
                               for r in slot_records},
        "slot_assertion_ok": bool(slot_checks)
                             and all(c["ok"] for c in slot_checks),
    }
    ok = not failures
    duration_ms = int((time.monotonic() - t0) * 1000)
    repro = _make_repro(program, cc, source, run_dir, failures)
    result = {
        "suite": "differential",
        "version": 1,
        "ok": ok,
        "seed": program.seed,
        "started_at": started_at,
        "duration_ms": duration_ms,
        "cc": {
            "path": str(cc),
            "size": cc.stat().st_size,
            "sha256": _sha256(cc),
        },
        "out_dir": str(run_dir),
        "source": str(source),
        "source_sha256": program.source_sha256,
        "expected": list(program.expected),
        "groups": [{
            "index": g.index,
            "threshold": g.threshold,
            "loop_n": g.loop_n,
            "branch_inputs": list(g.branch_inputs),
        } for g in program.groups],
        "variants": records,
        "cross_ok": cross_ok,
        "evidence": evidence,
        "failures": failures,
        "repro": repro,
    }
    result_path = run_dir / "result.json"
    result["result_json"] = str(result_path)
    with open(result_path, "w", encoding="utf-8", newline="\n") as fp:
        json.dump(result, fp, ensure_ascii=False, indent=2)
        fp.write("\n")
    if failures:
        with open(run_dir / "repro.json", "w", encoding="utf-8",
                  newline="\n") as fp:
            json.dump(repro, fp, ensure_ascii=False, indent=2)
            fp.write("\n")
        if not args.quiet:
            print("[differential] FAIL seed=%d failures=%d"
                  % (program.seed, len(failures)), file=sys.stderr)
            for item in failures[:8]:
                print("[differential]   %s %s: %s"
                      % (item["variant"], item["check"],
                         _clip(item["detail"], 500)), file=sys.stderr)
            print("[differential] repro -> %s" % (run_dir / "repro.json"),
                  file=sys.stderr)
    elif not args.quiet:
        print("[differential] PASS seed=%d variants=%d expected_lines=%d "
              "ir_hits=%d" % (program.seed, len(specs),
                              len(program.expected), ir_hits),
              file=sys.stderr)
    _json_print(result)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
