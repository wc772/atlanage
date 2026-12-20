#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""运行时用例的编译、执行和输出检查。"""

from __future__ import annotations

import argparse
import hashlib
import json
import os
import shutil
import subprocess
import sys
import tempfile
import time
import traceback
from dataclasses import dataclass
from datetime import datetime, timezone
from pathlib import Path

# 路径与常量
HERE = Path(__file__).resolve().parent
REPO = HERE.parent
CASES_DIR = HERE / "cases" / "runtime"
DEFAULT_CC = REPO / "AT-V2.exe"

COMPILE_TIMEOUT = 120.0
RUN_TIMEOUT = 20.0
TEXT_LIMIT = 7000

PRIVATE_REJECT_DIAG = "模块「运行库」未导出函数「隐藏」"


# 用例清单
@dataclass(frozen=True)
class RunCase:
    id: str
    entry: str
    expect: tuple[str, ...]
    expect_exit: int = 0
    desc: str = ""


@dataclass(frozen=True)
class Step:
    op: str                       # copy / compile / link / run
    args: tuple[str, ...]
    expect: tuple[str, ...] = ()
    expect_exit: int = 0


@dataclass(frozen=True)
class ModuleCase:
    id: str
    steps: tuple[Step, ...]
    desc: str = ""
    reject_private: bool = False


RUN_CASES: tuple[RunCase, ...] = (
    RunCase(
        id="try_exit",
        entry="case_try_exit.at",
        expect=("eval", "inner", "outer", "ret=value", "catch-final", "catch=caught",
                "override=42", "after=caller", "iteration=1", "iteration=2", "after=loop",
                "cleanup=nested", "rethrow=second:72", "cancel=cancelled",
                "caught-loop=1", "caught-loop=2", "counter=2"),
        desc="返回、循环跳转与捕获再抛出按层清理，最终内捕获不改写待重抛的异常",
    ),
    RunCase(
        id="task_try_exit",
        entry="case_task_try_exit.at",
        expect=("bubble-final", "error=bad", "task-final", "done=caught:task"),
        desc="失败结果冒泡与任务内捕获返回都须先执行最终",
    ),
    RunCase(
        id="task_capture_snapshot",
        entry="case_task_capture_snapshot.at",
        expect=("A=23,id:10,13", "B=43,id:20,23", "BOX=84"),
        desc="创建者返回后，任务保持当轮局部捕获快照与嵌套列表",
    ),
    RunCase(
        id="task_loop_same_name",
        entry="case_task_loop_same_name.at",
        expect=("OUT_I=100", "A=6", "B=46"),
        desc="两个任务各自同名局部循环计数器，互不串扰",
    ),
    RunCase(
        id="task_closure_exception",
        entry="case_task_closure_exception.at",
        expect=("C1=1", "C2=2", "CNT=2", "CATCH=skip", "R=110"),
        desc="任务内循环 + 全局函数字面量 + 任务内异常捕获",
    ),
    RunCase(
        id="task_channel_two",
        entry="case_task_channel_two.at",
        expect=("SUM=66", "T1=0", "T2=0"),
        desc="两个任务并发写同一通道，主任务接收后等待",
    ),
    RunCase(
        id='task_channel_handoff',
        entry='case_task_channel_handoff.at',
        expect=('SENT=512', 'ORDERED=512'),
        desc='队列空/满交替，多次切换后核对 512 个元素的值和顺序',
    ),
    RunCase(
        id="container_reference",
        entry="case_container_reference.at",
        expect=("A_LEN=3", "B_LEN=3", "A1=20", "B1=20",
                "INNER_LEN=2", "ALIAS_LEN=2", "TASK_LEN=2", "TASK_R=2"),
        desc="列表别名/元素原地写/嵌套容器/跨任务共享引用",
    ),
    RunCase(
        id="task_exception_escape",
        entry="case_task_exception_escape.at",
        expect=("WAITER=MAIN", "MAIN_CATCH=boom", "DONE"),
        expect_exit=0,
        desc="任务异常向主任务等待者重抛，catch 在主线程执行",
    ),
    RunCase(
        id="task_exception_caught_no_propagate",
        entry="case_task_exception_caught_no_propagate.at",
        expect=("LOCAL=caught", "R=5", "DONE"),
        desc="任务内已捕获异常不向等待者重抛",
    ),
    RunCase(
        id="task_exception_value_isolation",
        entry="case_task_exception_value_isolation.at",
        expect=("A_OK=50", "B_OK=50"),
        desc="两任务并发 throw/catch，atl_exc_value 每任务隔离",
    ),
    RunCase(
        id="task_exception_waiter_task",
        entry="case_task_exception_waiter_task.at",
        expect=("WAITER=TASK", "INNER_CATCH=inner", "OUTER_R=9", "DONE"),
        desc="任务作为等待者，异常在等待者任务上下文重抛",
    ),
    RunCase(
        id="task_exception_multi_waiter",
        entry="case_task_exception_multi_waiter.at",
        expect=("W1=shared", "W2=shared", "DONE"),
        desc="同一失败任务被多等待者重复看到，+584 不清",
    ),
    RunCase(
        id="task_exception_rethrow_isolation",
        entry="case_task_exception_rethrow_isolation.at",
        expect=("R1=one", "R2=two", "DONE"),
        desc="两任务并发 finally 重抛，atl_exc_value 每任务隔离",
    ),
)

MODULE_CASES: tuple[ModuleCase, ...] = (
    ModuleCase(
        id="module_public",
        desc="两个模块文件：导入、公开函数/公开全局访问",
        steps=(
            Step("copy", ("dep_math_lib.at", "dep_math_lib.at")),
            Step("copy", ("module_public_app.at", "module_public_app.at")),
            Step("compile", ("dep_math_lib.at", "dep_math_lib.obj")),
            Step("compile", ("module_public_app.at", "app.obj")),
            Step("link", ("app.exe", "app.obj", "dep_math_lib.obj")),
            Step("run", ("app.exe",), expect=("PUB=42", "SEVEN=7", "BASE=10")),
        ),
    ),
    ModuleCase(
        id="module_private_reject",
        desc="导入模块后访问私有函数必须被拒绝",
        reject_private=True,
        steps=(
            Step("copy", ("dep_math_lib.at", "dep_math_lib.at")),
            Step("copy", ("module_private_app.at", "module_private_app.at")),
            Step("compile", ("dep_math_lib.at", "dep_math_lib.obj")),
            Step("compile", ("module_private_app.at", "app.obj")),
        ),
    ),
    ModuleCase(
        id="module_dependency_change",
        desc="三模块依赖链：改叶子模块后重编重链，结果变化 10 -> 20",
        steps=(
            Step("copy", ("dep_chain_leaf_v1.at", "dep_chain_leaf.at")),
            Step("copy", ("dep_chain_mid.at", "dep_chain_mid.at")),
            Step("copy", ("module_chain_app.at", "module_chain_app.at")),
            Step("compile", ("dep_chain_leaf.at", "dep_chain_leaf.obj")),
            Step("compile", ("dep_chain_mid.at", "dep_chain_mid.obj")),
            Step("compile", ("module_chain_app.at", "app.obj")),
            Step("link", ("app_v1.exe", "app.obj", "dep_chain_mid.obj",
                          "dep_chain_leaf.obj")),
            Step("run", ("app_v1.exe",), expect=("VALUE=10",)),
            Step("copy", ("dep_chain_leaf_v2.at", "dep_chain_leaf.at")),
            Step("compile", ("dep_chain_leaf.at", "dep_chain_leaf.obj")),
            Step("link", ("app_v2.exe", "app.obj", "dep_chain_mid.obj",
                          "dep_chain_leaf.obj")),
            Step("run", ("app_v2.exe",), expect=("VALUE=20",)),
        ),
    ),
)

ALL_IDS: tuple[str, ...] = tuple(c.id for c in RUN_CASES + MODULE_CASES)


# 小工具
class ConfigError(Exception):
    pass


def _clip(text: str, limit: int = TEXT_LIMIT) -> str:
    if len(text) <= limit:
        return text
    head = limit // 4
    tail = limit - head
    return ("%s\n...<已截断 %d 字符>...\n%s"
            % (text[:head], len(text) - limit, text[-tail:]))


def _decode(data) -> str:
    if not data:
        return ""
    if isinstance(data, str):
        return data
    return data.decode("utf-8", "replace")


def _lines(text: str) -> list[str]:
    """按行精确比较，只去掉行尾空白和末尾换行；保留内部空行。"""
    norm = text.replace("\r\n", "\n").replace("\r", "\n")
    rows = norm.split("\n")
    if rows and rows[-1] == "":
        rows.pop()
    return [row.rstrip() for row in rows]


def _fmt_rc(rc) -> str:
    if rc is None:
        return "超时/无退出码"
    if rc >= 0x80000000:
        return "%d (0x%08X)" % (rc, rc)
    if rc < 0:
        return "%d (0x%08X)" % (rc, rc & 0xFFFFFFFF)
    return str(rc)


def _sha256(path: Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as fp:
        for chunk in iter(lambda: fp.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def _inside(child: Path, parent: Path) -> bool:
    try:
        child.relative_to(parent)
        return True
    except ValueError:
        return False


def _check(checks: list[dict], name: str, ok: bool, detail: str = "") -> None:
    checks.append({"name": name, "ok": bool(ok), "detail": detail})


def _all_ok(checks: list[dict]) -> bool:
    return all(item.get("ok") for item in checks)


def _first_failed(checks: list[dict]) -> str:
    for item in checks:
        if not item.get("ok"):
            detail = item.get("detail") or ""
            return "%s%s" % (item.get("name", "失败"),
                             (": " + detail) if detail else "")
    return "全部断言通过"


# 配置解析
def resolve_cc(raw: str | None) -> Path:
    if raw is None:
        path = DEFAULT_CC
    else:
        path = Path(raw)
        if not path.is_absolute():
            cwd_path = (Path.cwd() / path).resolve()
            repo_path = (REPO / path).resolve()
            path = cwd_path if cwd_path.exists() else repo_path
    path = path.resolve()
    if not path.is_file():
        raise ConfigError("找不到 --cc 编译器: %s" % path)
    return path


def resolve_out_parent(raw: str | None) -> Path:
    if raw is None:
        parent = Path(tempfile.gettempdir()) / "atlanage-runtime-suite"
    else:
        parent = Path(raw).expanduser().resolve()
    if _inside(parent, REPO):
        raise ConfigError(
            "拒绝把产物写进仓库工作目录: %s\n"
            "（本验收要求不污染工作目录；请把 --out 指向系统临时目录或仓库外路径）"
            % parent)
    try:
        parent.mkdir(parents=True, exist_ok=True)
    except OSError as exc:
        raise ConfigError("无法创建 --out 父目录 %s: %s" % (parent, exc))
    return parent


def make_run_dir(parent: Path) -> Path:
    stamp = datetime.now().strftime("%Y%m%d-%H%M%S")
    base = "runtime-%s-%d" % (stamp, os.getpid())
    candidate = parent / base
    n = 1
    while candidate.exists():
        candidate = parent / ("%s-%d" % (base, n))
        n += 1
    candidate.mkdir(parents=True)
    return candidate


# 子进程
def _run_proc(cmd: list[str], cwd: Path, timeout: float) -> dict:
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
        rc = proc.returncode
        out = _decode(proc.stdout)
        err = _decode(proc.stderr)
        timed_out = False
    except subprocess.TimeoutExpired as exc:
        rc = None
        out = _decode(exc.stdout)
        err = _decode(exc.stderr)
        timed_out = True
    except OSError as exc:
        rc = -1
        out = ""
        err = "无法启动子进程: %s" % exc
        timed_out = False
    return {
        "rc": rc,
        "timed_out": timed_out,
        "stdout": out,
        "stderr": err,
        "duration_ms": int((time.monotonic() - started) * 1000),
    }


def _proc_record(op: str, cmd: list[str], cwd: Path, timeout: float) -> tuple[dict, dict]:
    raw = _run_proc(cmd, cwd, timeout)
    rec = {
        "op": op,
        "cmd": [str(x) for x in cmd],
        "cwd": str(cwd),
        "rc": raw["rc"],
        "rc_text": _fmt_rc(raw["rc"]),
        "timed_out": raw["timed_out"],
        "duration_ms": raw["duration_ms"],
        "stdout": _clip(raw["stdout"]),
        "stderr": _clip(raw["stderr"]),
    }
    return rec, raw


# 运行用例（单文件 -exe）
def repeat_case(case, cwd, args, result):
    """使用同一份二进制逐轮断言。首次失败即停止并保留当轮日志，不以重试掩盖竞态。"""
    result['repeat_requested'] = args.repeat
    result['repeat_passed'] = 1
    for iteration in range(2, args.repeat + 1):
        rec, raw = _proc_record('run', [str(cwd / 'app.exe')], cwd, args.run_timeout)
        ok = (not raw['timed_out'] and not raw['stderr'] and raw['rc'] == case.expect_exit and
              _lines(raw['stdout']) == list(case.expect))
        if not ok:
            rec.update(iteration=iteration, ok=False)
            result['steps'].append(rec)
            result['status'] = 'fail'
            result['message'] = f"第 {iteration} 次运行失败 rc={rec['rc_text']} stderr={rec['stderr'][:300]!r}"
            _check(result['checks'], '重复运行', False, result['message'])
            return
        result['repeat_passed'] = iteration
    _check(result['checks'], '重复运行', True)
    result['message'] = f'{args.repeat}/{args.repeat} 全部断言通过'


def run_run_case(case: RunCase, cc: Path, run_dir: Path,
                 compile_timeout: float, run_timeout: float) -> dict:
    case_dir = run_dir / case.id
    case_dir.mkdir()
    src = CASES_DIR / case.entry
    steps: list[dict] = []
    checks: list[dict] = []

    if not src.is_file():
        return {
            "id": case.id, "kind": "run", "desc": case.desc,
            "status": "error", "message": "缺少用例源文件: %s" % src,
            "checks": checks, "steps": steps,
        }

    shutil.copyfile(src, case_dir / case.entry)
    compile_cmd = [cc, "-exe", case.entry, "-out=app.exe"]
    comp, raw = _proc_record("compile", compile_cmd, case_dir, compile_timeout)
    exe = case_dir / "app.exe"
    comp["artifact"] = "app.exe"
    comp["artifact_exists"] = exe.is_file()
    comp["ok"] = (not raw["timed_out"] and raw["rc"] == 0 and exe.is_file())
    steps.append(comp)
    _check(checks, "编译成功并产出 app.exe", comp["ok"],
           "" if comp["ok"] else "rc=%s, exe=%s, stderr=%s"
           % (comp["rc_text"], comp["artifact_exists"],
              _clip(comp["stderr"], 1200)))

    if comp["ok"]:
        runrec, runraw = _proc_record("run", [str(exe)], case_dir, run_timeout)
        actual = _lines(runraw["stdout"])
        expect = list(case.expect)
        runrec["expect"] = expect
        runrec["expect_exit"] = case.expect_exit
        runrec["stdout_lines"] = actual
        runrec["output_match"] = (actual == expect)
        runrec["exit_match"] = (not runraw["timed_out"]
                                and runraw["rc"] == case.expect_exit)
        runrec["ok"] = runrec["output_match"] and runrec["exit_match"] and not runraw["stderr"]
        steps.append(runrec)
        _check(checks, "运行标准错误为空", not runraw["stderr"], _clip(runraw["stderr"], 300))
        _check(checks, "运行输出精确匹配", runrec["output_match"],
               "" if runrec["output_match"]
               else "期望=%r 实际=%r" % (expect, actual))
        _check(checks, "退出码符合预期", runrec["exit_match"],
               "" if runrec["exit_match"]
               else "期望=%s 实际=%s" % (case.expect_exit,
                                         runrec["rc_text"]))
    else:
        _check(checks, "运行输出精确匹配", False, "编译未产出 app.exe")
        _check(checks, "退出码符合预期", False, "编译未产出 app.exe")

    ok = _all_ok(checks)
    return {
        "id": case.id, "kind": "run", "desc": case.desc,
        "status": "pass" if ok else "fail",
        "message": _first_failed(checks),
        "expect": {"lines": list(case.expect), "exit": case.expect_exit},
        "checks": checks, "steps": steps,
    }


# 模块用例（多文件 -c / -link）
def _module_step_compile(step: Step, case_dir: Path, cc: Path,
                         timeout: float) -> dict:
    src_name, obj_name = step.args
    src = case_dir / src_name
    cmd = [cc, "-c", src_name, "-out=" + obj_name]
    if not src.is_file():
        return {
            "op": "compile", "cmd": [str(x) for x in cmd],
            "skipped": "缺少源文件 %s" % src_name, "ok": False,
        }
    rec, raw = _proc_record("compile", cmd, case_dir, timeout)
    obj = case_dir / obj_name
    meta = Path(str(obj) + ".atmeta")
    rec["artifact"] = obj_name
    rec["artifact_exists"] = obj.is_file() and obj.stat().st_size > 0
    rec["meta_exists"] = meta.is_file() and meta.stat().st_size > 0
    rec["ok"] = (not raw["timed_out"] and raw["rc"] == 0
                 and rec["artifact_exists"] and rec["meta_exists"])
    return rec


def _module_step_link(step: Step, case_dir: Path, cc: Path,
                      timeout: float) -> dict:
    exe_name = step.args[0]
    objs = list(step.args[1:])
    cmd = [cc, "-link"] + objs + ["-out=" + exe_name]
    missing = [name for name in objs if not (case_dir / name).is_file()]
    if missing:
        return {
            "op": "link", "cmd": [str(x) for x in cmd],
            "skipped": "缺少 obj: %s" % ", ".join(missing), "ok": False,
        }
    rec, raw = _proc_record("link", cmd, case_dir, timeout)
    exe = case_dir / exe_name
    rec["artifact"] = exe_name
    rec["artifact_exists"] = exe.is_file() and exe.stat().st_size > 0
    rec["ok"] = (not raw["timed_out"] and raw["rc"] == 0
                 and rec["artifact_exists"])
    return rec


def _module_step_run(step: Step, case_dir: Path,
                     timeout: float) -> dict:
    exe_name = step.args[0]
    exe = case_dir / exe_name
    if not exe.is_file():
        return {
            "op": "run", "exe": exe_name, "skipped": "缺少可执行文件 %s" % exe_name,
            "ok": False,
        }
    rec, raw = _proc_record("run", [str(exe)], case_dir, timeout)
    actual = _lines(raw["stdout"])
    expect = list(step.expect)
    rec["exe"] = exe_name
    rec["stdout_lines"] = actual
    rec["expect"] = expect
    rec["expect_exit"] = step.expect_exit
    rec["output_match"] = (actual == expect) if expect else None
    rec["exit_match"] = (not raw["timed_out"] and raw["rc"] == step.expect_exit)
    rec['ok'] = bool(rec['output_match']) and rec['exit_match'] and not raw["stderr"]
    return rec


def _metadata_checks(case_dir: Path, checks: list[dict]) -> None:
    meta_path = case_dir / "dep_math_lib.obj.atmeta"
    if not meta_path.is_file():
        _check(checks, "模块导出表存在", False, "缺少 %s" % meta_path.name)
        return
    try:
        meta = meta_path.read_text(encoding="utf-8", errors="replace")
    except OSError as exc:
        _check(checks, "模块导出表可读", False, str(exc))
        return
    public_ok = ("FUNC|加一|" in meta and "FUNC|七|" in meta)
    private_hidden = ("FUNC|隐藏|" not in meta)
    _check(checks, "公开函数写入导出表", public_ok,
           "" if public_ok else "导出表缺少 加一/七")
    _check(checks, "私有函数不写入导出表", private_hidden,
           "" if private_hidden else "导出表泄漏了 隐藏")


def _private_verdict(steps: list[dict], checks: list[dict],
                     case_dir: Path) -> bool:
    # A later link error, timeout or process crash must not count as a rejection.
    compiles = [s for s in steps if s.get('op') == 'compile']
    app = compiles[-1] if len(compiles) == 2 else {}
    diag = app.get('stderr') or ''
    rejected = (app.get('rc') == 1 and not app.get('timed_out')
                and '[语义错误]' in diag and PRIVATE_REJECT_DIAG in diag)
    _check(checks, '依赖模块编译成功', bool(compiles and compiles[0].get('ok')))
    _check(checks, '私有函数调用在语义阶段被拒绝', rejected, _clip(diag, 1200))
    _check(checks, '拒绝后无应用产物', not any((case_dir / name).exists() for name in
           ('app.obj', 'app.obj.atmeta', 'app.exe')))
    _metadata_checks(case_dir, checks)
    return rejected


def run_module_case(case: ModuleCase, cc: Path, run_dir: Path,
                    compile_timeout: float, run_timeout: float) -> dict:
    case_dir = run_dir / case.id
    case_dir.mkdir()
    steps: list[dict] = []
    checks: list[dict] = []

    for step in case.steps:
        if steps and not steps[-1].get('ok'):
            break
        if step.op == "copy":
            src_name, dst_name = step.args
            src = CASES_DIR / src_name
            dst = case_dir / dst_name
            if not src.is_file():
                steps.append({
                    "op": "copy", "src": src_name, "dst": dst_name,
                    "ok": False, "error": "缺少源文件",
                })
                continue
            try:
                shutil.copyfile(src, dst)
                steps.append({
                    "op": "copy", "src": src_name, "dst": dst_name,
                    "ok": True,
                })
            except OSError as exc:
                steps.append({
                    "op": "copy", "src": src_name, "dst": dst_name,
                    "ok": False, "error": str(exc),
                })
        elif step.op == "compile":
            steps.append(_module_step_compile(step, case_dir, cc,
                                              compile_timeout))
        elif step.op == "link":
            steps.append(_module_step_link(step, case_dir, cc,
                                           compile_timeout))
        elif step.op == "run":
            steps.append(_module_step_run(step, case_dir, run_timeout))
        else:
            steps.append({"op": step.op, "ok": False,
                          "error": "未知步骤类型"})
    _check(checks, '全部源文件复制成功', all(s.get('ok') for s in steps if s['op'] == 'copy'))
    if case.reject_private:
        rejected = _private_verdict(steps, checks, case_dir)
        ok = rejected and _all_ok(checks)
    else:
        build_steps = [s for s in steps if s.get("op") in ("compile", "link")]
        run_steps = [s for s in steps if s.get("op") == "run"]
        _check(checks, "构建链全部成功", all(s.get("ok") for s in build_steps),
               "" if all(s.get("ok") for s in build_steps)
               else "失败步骤: %s" % ", ".join(
                   s.get("op", "?") + ":" + str(s.get("rc_text") or s.get("skipped"))
                   for s in build_steps if not s.get("ok")))
        for idx, rec in enumerate(run_steps, 1):
            _check(checks, "运行 %d 标准错误为空" % idx, rec.get("stderr") == "",
                   _clip(rec.get("stderr", ""), 300))
            _check(checks, "运行 %d 输出精确匹配" % idx,
                   rec.get("output_match") is True,
                   "" if rec.get("output_match")
                   else "期望=%r 实际=%r" % (rec.get("expect"),
                                             rec.get("stdout_lines")))
            _check(checks, "运行 %d 退出码符合预期" % idx,
                   rec.get("exit_match") is True,
                   "" if rec.get("exit_match")
                   else "期望=%s 实际=%s" % (rec.get("expect_exit"),
                                             rec.get("rc_text")))
        ok = _all_ok(checks)

    return {
        "id": case.id, "kind": "module", "desc": case.desc,
        "status": "pass" if ok else "fail",
        "message": _first_failed(checks),
        "expect": {"rejected": True} if case.reject_private else {
            "runs": [{"lines": list(s.expect), "exit": s.expect_exit}
                     for s in case.steps if s.op == "run"]
        },
        "checks": checks, "steps": steps,
    }


# 主流程
def _json_print(payload: dict) -> None:
    text = json.dumps(payload, ensure_ascii=False, indent=2)
    try:
        sys.stdout.reconfigure(encoding="utf-8")
    except (AttributeError, ValueError):
        pass
    print(text)


def _select_cases(case_ids: list[str] | None) -> list[tuple[str, object]]:
    wanted = None
    if case_ids:
        wanted = set()
        for item in case_ids:
            for part in str(item).split(","):
                part = part.strip()
                if part:
                    wanted.add(part)
        unknown = sorted(wanted - set(ALL_IDS))
        if unknown:
            raise ConfigError("未知用例: %s；可用: %s"
                              % (", ".join(unknown), ", ".join(ALL_IDS)))
    selected: list[tuple[str, object]] = []
    for case in RUN_CASES:
        if wanted is None or case.id in wanted:
            selected.append(("run", case))
    for case in MODULE_CASES:
        if wanted is None or case.id in wanted:
            selected.append(("module", case))
    return selected


def _utf8_console() -> None:
    for stream in (sys.stdout, sys.stderr):
        try:
            stream.reconfigure(encoding="utf-8")
        except (AttributeError, ValueError):
            pass


def main(argv: list[str] | None = None) -> int:
    _utf8_console()
    parser = argparse.ArgumentParser(
        prog="runtime_suite.py",
        description="Atlanage 运行时 / 模块工程验收（独立 cwd + 超时 + JSON）")
    parser.add_argument("--cc", default=None,
                        help="候选编译器路径（默认仓库根 AT-V2.exe）")
    parser.add_argument("--out", default=None,
                        help="输出父目录（默认系统临时目录；禁止指向仓库内）")
    parser.add_argument("--case", action="append", default=None,
                        help="只跑指定用例，可重复或逗号分隔")
    parser.add_argument("--list", action="store_true", help="列出用例后退出")
    parser.add_argument("--compile-timeout", type=float, default=COMPILE_TIMEOUT,
                        help="单次编译/链接超时秒数（默认 %g）" % COMPILE_TIMEOUT)
    parser.add_argument("--run-timeout", type=float, default=RUN_TIMEOUT,
                        help="单次运行超时秒数（默认 %g）" % RUN_TIMEOUT)
    parser.add_argument('--repeat', type=int, default=1,
                        help='单文件用例只编译一次，串行重复启动并逐次断言（含首轮）')
    parser.add_argument("--quiet", action="store_true", help="不在 stderr 打进度")
    args = parser.parse_args(argv)

    if args.list:
        for kind, case in _select_cases(args.case):
            print("%-28s %-7s %s" % (case.id, kind, case.desc or ""))
        return 0

    try:
        cc = resolve_cc(args.cc)
        out_parent = resolve_out_parent(args.out)
        selected = _select_cases(args.case)
        if not selected:
            raise ConfigError("没有选中任何用例")
        if args.repeat < 1:
            raise ConfigError('--repeat 必须大于零')
        if args.compile_timeout <= 0 or args.run_timeout <= 0:
            raise ConfigError("超时必须大于 0")
    except ConfigError as exc:
        _json_print({"suite": "runtime", "ok": False, "error": str(exc)})
        return 2

    run_dir = make_run_dir(out_parent)
    started_at = datetime.now(timezone.utc).isoformat()
    t0 = time.monotonic()
    results: list[dict] = []

    for kind, case in selected:
        if not args.quiet:
            print("[runtime-suite] RUN  %s" % case.id, file=sys.stderr,
                  flush=True)
        try:
            if kind == "run":
                result = run_run_case(case, cc, run_dir,
                                      args.compile_timeout, args.run_timeout)
                if result['status'] == 'pass' and args.repeat > 1:
                    repeat_case(case, run_dir / case.id, args, result)
            else:
                result = run_module_case(case, cc, run_dir,
                                         args.compile_timeout, args.run_timeout)
        except Exception:
            result = {
                "id": case.id, "kind": kind,
                "desc": getattr(case, "desc", ""),
                "status": "error",
                "message": "验收驱动异常: %s"
                           % traceback.format_exc().strip().splitlines()[-1],
                "traceback": _clip(traceback.format_exc()),
                "checks": [], "steps": [],
            }
        results.append(result)
        if not args.quiet:
            mark = "PASS" if result["status"] == "pass" else "FAIL"
            print("[runtime-suite] %s %s: %s"
                  % (mark, result["id"], result.get("message", "")),
                  file=sys.stderr, flush=True)

    duration_ms = int((time.monotonic() - t0) * 1000)
    passed = sum(1 for r in results if r["status"] == "pass")
    failed = sum(1 for r in results if r["status"] == "fail")
    errored = sum(1 for r in results if r["status"] == "error")
    summary = {
        "total": len(results),
        "passed": passed,
        "failed": failed,
        "errored": errored,
    }
    result = {
        "suite": "runtime",
        "version": 1,
        "ok": failed == 0 and errored == 0,
        "started_at": started_at,
        "duration_ms": duration_ms,
        "cc": {
            "path": str(cc),
            "size": cc.stat().st_size,
            "sha256": _sha256(cc),
        },
        "out_dir": str(run_dir),
        "summary": summary,
        "cases": results,
    }
    result_path = run_dir / "result.json"
    result["result_json"] = str(result_path)
    with open(result_path, "w", encoding="utf-8", newline="\n") as fp:
        json.dump(result, fp, ensure_ascii=False, indent=2)
        fp.write("\n")
    _json_print(result)
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
