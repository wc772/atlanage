#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""检查构建验证脚本的参数和退出码。"""
from __future__ import annotations

import importlib.util
import json
import os
import subprocess
import sys
import tempfile

import pytest

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = os.path.join(ROOT, "AT-V2.exe")
CC_PRESENT = os.path.exists(EXE)

needs_cc = pytest.mark.skipif(
    not CC_PRESENT, reason="仓库根缺少可用编译器 AT-V2.exe")

if ROOT not in sys.path:            # 让 atcli_project / atcli_trim 可导入
    sys.path.insert(0, ROOT)


def _load(module_name, filename):
    """按路径加载脚本模块（两个脚本导入时都没有副作用）。"""
    path = os.path.join(ROOT, filename)
    spec = importlib.util.spec_from_file_location(module_name, path)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


accept = _load("accept_under_test", "_accept.py")
errs = _load("accept_errors_under_test", "_accept_errors.py")


# 工具
def run_script(filename, args, env_extra=None, timeout=900):
    """跑一个验收入口，返回 CompletedProcess（文本模式）。"""
    env = os.environ.copy()
    env.pop("ATL_ACCEPT_SELFHOST_SRC", None)
    if env_extra:
        env.update(env_extra)
    return subprocess.run([sys.executable, os.path.join(ROOT, filename)] + list(args),
                          cwd=ROOT, env=env, stdin=subprocess.DEVNULL,
                          capture_output=True, text=True,
                          encoding="utf-8", errors="replace", timeout=timeout)


def root_files():
    """仓库根一层的普通文件 -> (size, mtime_ns)，用于证明"不覆盖用户文件"。"""
    snap = {}
    for name in os.listdir(ROOT):
        p = os.path.join(ROOT, name)
        if os.path.isfile(p):
            st = os.stat(p)
            snap[name] = (st.st_size, st.st_mtime_ns)
    return snap


def outcome(compile_rc=0, run_rc=None, cerr="", rerr="", has_exe=None):
    """合成一次观测，喂给 judge()（不真的调编译器）。"""
    return {"compile_rc": compile_rc,
            "run_rc": run_rc,
            "cerr": cerr, "rerr": rerr,
            "has_exe": (run_rc is not None) if has_exe is None else has_exe}


def judge_row(scen, out):
    """跑一次 judge() 并组装 aggregate() 需要的行。"""
    failed, stage, diag, chk, reason = errs.judge(scen, out)
    noise = ""
    if scen[2] == "ok":
        noise = " ".join(errs.meaningful(out["cerr"]) + errs.meaningful(out["rerr"]))
    return {"name": scen[0], "want": scen[2], "kw": scen[3],
            "failed": failed, "stage": stage, "chk": chk,
            "err_noise": noise, "reason": reason}


GOOD_COMPILE_DIAG = "杂鱼~ x.at [语法错误] 第2行:第5列: 意外的 token —— 欧尼酱真废物\n"
GOOD_RUNTIME_DIAG = "[运行时错误] 整数除以零 —— 欧尼酱,除数检查一下啦\n"


# 1. 契约层
def test_contract_commands_match_atcli_project():
    """atcli_project.py 里三个节点的命令串必须仍然成立（原契约）。"""
    import atcli_project

    nodes = {n.name: n for n in atcli_project.make_graph()}
    for name in ("tests", "tests.fast", "errtests"):
        assert name in nodes, "atcli_project 缺少节点 %s" % name
    # cmd 是 lambda c: [...]; 传 None 即可取到命令串（不读 ctx）
    assert nodes["tests"].cmd(None) == ["python", "_accept.py", "--no-size"]
    assert nodes["tests.fast"].cmd(None) == ["python", "_accept.py", "--no-size", "--fast"]
    assert nodes["errtests"].cmd(None) == ["python", "_accept_errors.py"]
    assert nodes["tests"].side_effect and nodes["tests.fast"].side_effect
    assert nodes["errtests"].side_effect


def test_default_compiler_is_root_and_env_overrides(monkeypatch, tmp_path):
    """默认 = 仓库根 AT-V2.exe；ATL_TEST_CC 支持绝对/相对覆盖。"""
    monkeypatch.delenv("ATL_TEST_CC", raising=False)
    cc, why = accept.resolve_cc()
    assert cc == os.path.join(ROOT, "AT-V2.exe")
    assert "默认" in why

    monkeypatch.setenv("ATL_TEST_CC", EXE)
    assert accept.resolve_cc()[0] == os.path.abspath(EXE)

    monkeypatch.setenv("ATL_TEST_CC", "AT-V2.exe")          # 相对仓库根
    assert accept.resolve_cc()[0] == os.path.abspath(EXE)

    monkeypatch.setenv("ATL_TEST_CC", os.path.join("自定", "候选.exe"))
    assert accept.resolve_cc()[0] == os.path.abspath(
        os.path.join(ROOT, "自定", "候选.exe"))

    # 错误诊断入口解析规则一致
    monkeypatch.delenv("ATL_TEST_CC", raising=False)
    assert errs.resolve_cc()[0] == os.path.join(ROOT, "AT-V2.exe")


def test_help_documents_contract_flags():
    r = run_script("_accept.py", ["--help"])
    assert r.returncode == 0, r.stderr
    for flag in ("--fast", "--no-size", "--set-baseline", "--json"):
        assert flag in r.stdout

    r2 = run_script("_accept_errors.py", ["--help"])
    assert r2.returncode == 0, r2.stderr
    for al in ("AL1", "AL8"):
        assert al in r2.stdout


def test_no_ignored_side_effects_on_import():
    """两个入口被 import 时不得跑验收、不得建临时目录。"""
    assert len(accept.REGRESSION) == 12
    assert len(accept.TFIX) == 8
    assert callable(accept.main) and callable(errs.main)
    names = [s[0] for s in errs.SCEN]
    for need in ("语义_未知命名空间", "语义_未知modcall", "语义_未定义变量"):
        assert need in names


# 检查退出码和报告的一致性。
def test_missing_compiler_is_loud_env_error(tmp_path):
    """编译器不存在 ⇒ rc=2 + 清楚的原因，绝不 traceback、绝不判绿。"""
    bogus = str(tmp_path / "no_such_compiler.exe")
    r = run_script("_accept.py", ["--fast", "--no-size"],
                   {"ATL_TEST_CC": bogus}, timeout=120)
    assert r.returncode == 2, (r.returncode, r.stdout[-800:], r.stderr[-800:])
    assert "编译器不可用" in r.stdout or "不存在" in r.stdout
    assert "Traceback" not in (r.stdout + r.stderr)

    r2 = run_script("_accept_errors.py", [], {"ATL_TEST_CC": bogus}, timeout=120)
    assert r2.returncode == 2
    assert "不存在" in r2.stdout
    assert "Traceback" not in (r2.stdout + r2.stderr)


@needs_cc
def test_truncated_compiler_is_rejected():
    """残缺链接（尺寸远低于基线）必须被闸门挡住。"""
    with tempfile.TemporaryDirectory(prefix="atl_gate_") as tmp:
        ok, why = accept.compiler_gate(EXE, 10 ** 9, tmp)
        assert not ok
        assert "残缺" in why


def test_missing_t_fixture_is_red_by_default(monkeypatch, tmp_path):
    """夹具缺失不能悄悄变成"通过"；--allow-missing 才降级为 SKIP。"""
    monkeypatch.setattr(accept, "TFIX_DIRS", ("_根本不存在的目录",))
    res = {}
    assert accept.find_fixture("t1_format") == (None, None)

    npass, nfail, nskip = accept.run_tfix(EXE, False, res)
    assert (npass, nfail, nskip) == (0, 8, 0)
    assert all(r["verdict"] == "fail" for r in res["t18_cases"])

    res2 = {}
    npass2, nfail2, nskip2 = accept.run_tfix(EXE, True, res2)
    assert (npass2, nfail2, nskip2) == (0, 0, 8)
    assert all(r["verdict"] == "skip" for r in res2["t18_cases"])


def test_fixture_fallback_dir_is_usable(monkeypatch):
    """_regression/ 之外还有 atlanage/回归测试/ 这套同内容夹具可兜底。"""
    rel, abs_p = accept.find_fixture("t1_format")
    assert abs_p is not None and os.path.exists(abs_p)
    assert rel.endswith("t1_format.at")

    alt = os.path.join("atlanage", "回归测试")
    if os.path.isdir(os.path.join(ROOT, alt)):
        monkeypatch.setattr(accept, "TFIX_DIRS", (alt,))
        rel2, abs2 = accept.find_fixture("t1_format")
        assert abs2 is not None and os.path.exists(abs2)
        # 两处夹具内容必须一致，否则"默认处理"就是换了套夹具
        with open(os.path.abspath(abs_p), "rb") as f1, \
                open(os.path.abspath(abs2), "rb") as f2:
            assert f1.read() == f2.read()


@needs_cc
def test_fast_gate_is_green_isolated_and_json_reports_truth(tmp_path):
    """检查快速测试的隔离目录和 JSON 结果。"""
    jp = str(tmp_path / "accept.json")
    before = root_files()
    r = run_script("_accept.py", ["--fast", "--no-size", "--json", jp],
                   timeout=1200)
    after = root_files()

    assert r.returncode == 0, (r.stdout[-3000:], r.stderr[-2000:])
    assert "回归 PASS=12 FAIL=0" in r.stdout
    assert "t1-t8 PASS=8 FAIL=0" in r.stdout
    assert "验收通过" in r.stdout
    assert "Traceback" not in r.stderr

    assert set(after) - set(before) == set(), "验收往仓库根写了新文件: %s" % (
        set(after) - set(before))
    changed = [n for n in before if before[n] != after.get(n)]
    assert changed == [], "验收改动了仓库根既有文件: %s" % changed

    with open(jp, encoding="utf-8") as f:
        data = json.load(f)
    assert data["passed"] is True
    assert data["failures"] == []
    assert data["selfhost_skipped"] is True
    assert data["reg_pass"] == 12 and data["reg_fail"] == 0
    assert data["t18_pass"] == 8 and data["t18_fail"] == 0
    assert len(data["reg_cases"]) == 12 and all(c["ok"] for c in data["reg_cases"])
    assert os.path.normcase(data['cc']) == os.path.normcase(accept.resolve_cc()[0])
    # 临时目录应在系统 temp 下，不在仓库里
    tmpdir = os.path.abspath(data["tmp"])
    assert not tmpdir.lower().startswith(os.path.abspath(ROOT).lower())
    assert not os.path.exists(tmpdir), "临时目录未被清理"


# 3. 判定层：AL 语义（不依赖当前编译器状态）
def test_al_honesty_matrix():
    """合成观测 → AL 判定必须真的会红。这是"不假绿"的核心。"""
    ok_scen = ("正常_例子", '打印("x");\n', "ok", None)
    cmp_scen = ("编译_例子", "x\n", "compile", "语法")
    run_scen = ("运行_例子", "x\n", "run-fault", "运行时")

    rows = [
        judge_row(cmp_scen, outcome(compile_rc=1, cerr=GOOD_COMPILE_DIAG)),
        judge_row(run_scen, outcome(compile_rc=0, run_rc=70, rerr=GOOD_RUNTIME_DIAG)),
        judge_row(ok_scen, outcome(compile_rc=0, run_rc=0)),
    ]
    als = errs.aggregate(rows)
    assert all(als[al]["pass"] for al in als), {
        al: als[al] for al in als if not als[al]["pass"]}
    assert als["AL1"]["applied"] == 1 and als["AL4"]["applied"] == 1
    assert als["AL4"]["applied"] == 1 and als["AL5"]["applied"] == 1
    assert als["AL7"]["applied"] == 2 and als["AL8"]["applied"] == 1

    silent = [judge_row(cmp_scen, outcome(compile_rc=0)),
              judge_row(run_scen, outcome(compile_rc=0, run_rc=0))]
    als = errs.aggregate(silent)
    assert als["AL7"]["pass"] is False
    assert len(als["AL7"]["bad"]) == 2
    assert als["AL1"]["applied"] == 0 and als["AL2"]["applied"] == 0

    als = errs.aggregate([judge_row(cmp_scen, outcome(compile_rc=1))])
    assert als["AL1"]["pass"] is False

    als = errs.aggregate([judge_row(
        run_scen, outcome(compile_rc=0, run_rc=70, rerr=""))])
    assert als["AL2"]["pass"] is False

    als = errs.aggregate([judge_row(
        ("语义_例子", "x\n", "compile", "语义"),
        outcome(compile_rc=1,
                cerr="杂鱼~ [语法错误] 第1行:第1列: 坏 —— 欧尼酱\n"))])
    assert als["AL3"]["pass"] is False
    assert als["AL1"]["pass"] is True        # 有诊断, 只是类别不对

    als = errs.aggregate([judge_row(
        cmp_scen, outcome(compile_rc=1,
                          cerr="杂鱼~ [语法错误] 意外的 token —— 欧尼酱\n"))])
    assert als["AL4"]["pass"] is False and als["AL5"]["pass"] is False
    assert als["AL1"]["pass"] and als["AL3"]["pass"] and als["AL6"]["pass"]

    als = errs.aggregate([judge_row(
        cmp_scen, outcome(compile_rc=1,
                          cerr="[语法错误] 第1行:第1列: 意外的 token\n"))])
    assert als["AL6"]["pass"] is False

    rows = [judge_row(run_scen, outcome(compile_rc=0, run_rc=70,
                                        rerr=GOOD_RUNTIME_DIAG))]
    als = errs.aggregate(rows)
    assert als["AL2"]["pass"] and als["AL3"]["pass"] and als["AL6"]["pass"]
    assert als["AL4"]["applied"] == 0 and als["AL5"]["applied"] == 0

    als = errs.aggregate([judge_row(ok_scen, outcome(compile_rc=1,
                                                    cerr="boom"))])
    assert als["AL8"]["pass"] is False

    als = errs.aggregate([judge_row(
        ok_scen, outcome(compile_rc=0, run_rc=0, rerr="奇怪的东西\n"))])
    assert als["AL8"]["pass"] is False
    # 但 [mem:] 工作集噪音不算噪音
    als = errs.aggregate([judge_row(
        ok_scen, outcome(compile_rc=0, run_rc=0, rerr="[mem: 1234 KiB]\n"))])
    assert als["AL8"]["pass"] is True


def test_expect_run_fault_that_never_compiled_is_red():
    """期望"跑到崩"却连 exe 都没产出 ⇒ 不能算通过（阶段错了就是错）。"""
    run_scen = ("运行_例子", "x\n", "run-fault", "运行时")
    row = judge_row(run_scen, outcome(compile_rc=1, cerr="",
                                      has_exe=False))
    assert row["failed"] is True
    assert row["stage"] == "compile"
    als = errs.aggregate([row])
    assert als["AL1"]["pass"] is False       # 编译失败却没有任何诊断
    assert als["AL7"]["pass"] is True        # "失败"这件事本身成立了


def test_fault_diag_accepts_either_stage():
    """fault-diag: 编译期能定就编译期红, 否则运行期给诊断也算成立。"""
    scen = ("语义_除零变量", "x\n", "fault-diag", "运行时")
    r1 = judge_row(scen, outcome(compile_rc=1,
                                 cerr="杂鱼~ [语义错误] 第1行:第1列: 除零 —— 欧尼酱\n"))
    assert r1["failed"] and r1["stage"] == "compile" and r1["chk"]["AL3"] is True
    r2 = judge_row(scen, outcome(compile_rc=0, run_rc=70,
                                 rerr=GOOD_RUNTIME_DIAG))
    assert r2["failed"] and r2["stage"] == "run" and r2["chk"]["AL2"] is True
    r3 = judge_row(scen, outcome(compile_rc=0, run_rc=0))
    assert r3["failed"] is False


# 4. errtests 集成：退出码必须与 AL 判定一致
@pytest.fixture(scope="module")
def errtests_run(tmp_path_factory):
    if not CC_PRESENT:
        pytest.skip("仓库根缺少可用编译器 AT-V2.exe")
    jp = str(tmp_path_factory.mktemp("errjson") / "err.json")
    r = run_script("_accept_errors.py", ["--json", jp], timeout=1200)
    data = None
    if os.path.exists(jp):
        with open(jp, encoding="utf-8") as f:
            data = json.load(f)
    return r, data


def test_errtests_exit_code_matches_al_verdict(errtests_run):
    """rc==0 当且仅当 AL1..AL8 全过。"""
    r, data = errtests_run
    assert r.returncode in (0, 1), (r.returncode, r.stdout[-2000:], r.stderr[-2000:])
    assert "Traceback" not in r.stderr
    assert data is not None, r.stdout[-2000:]
    assert set(data["al"]) == {"AL%d" % i for i in range(1, 9)}
    all_al = all(v["pass"] for v in data["al"].values())
    assert data["ok"] == all_al
    assert (r.returncode == 0) == data["ok"]
    assert (data["silent"] == []) == data["al"]["AL7"]["pass"]
    assert data["total"] == len(errs.SCEN) == len(data["scenarios"])
    for al in ("AL1", "AL4", "AL7", "AL8"):
        assert al in r.stdout


def test_errtests_scenario_outcomes_are_consistent(errtests_run):
    """每条场景的 verdict / failed / 阶段信息不得自相矛盾。"""
    _r, data = errtests_run
    for s in data["scenarios"]:
        if s["want"] == "ok":
            continue
        if s["failed"]:
            assert s["stage"] in ("compile", "run"), s
            assert s["chk"], s
        else:
            assert s["verdict"].startswith("FAIL")
        if s["want"] == "compile" and s["failed"]:
            assert s["stage"] == "compile"
        if s["want"] == "run-fault" and s["failed"] and s["stage"] == "run":
            assert s["run_rc"] not in (0, None)
