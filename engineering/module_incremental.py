#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""检查模块依赖变化时的增量编译和缓存命中情况。"""

from __future__ import annotations

import argparse
import contextlib
import hashlib
import io
import json
import os
import shutil
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent
sys.path.insert(0, str(REPO))

import atcli_engine as eng  # noqa: E402

CASE_DIR = HERE / "cases" / "runtime"
DEFAULT_CC = REPO / "AT-V2.exe"

COMPILE_NODES = ("leaf", "mid", "app")
LINK_NODE = "link"
VERIFY_NODE = "verify_run"


# 编译器解析
def resolve_cc(cli=None, env=None):
    """--cc > ATL_TEST_CC > 默认候选。返回绝对路径；不存在则抛 FileNotFoundError。"""
    env = os.environ if env is None else env
    raw = cli or env.get("ATL_TEST_CC") or str(DEFAULT_CC)
    path = Path(raw)
    if not path.is_absolute():
        cwd_path = (Path.cwd() / path).resolve()
        repo_path = (REPO / path).resolve()
        path = cwd_path if cwd_path.exists() else repo_path
    path = path.resolve()
    if not path.is_file():
        raise FileNotFoundError("找不到编译器: %s" % path)
    return str(path)


# 隔离目录
def _write(path: Path, text: str):
    path.parent.mkdir(parents=True, exist_ok=True)
    with open(path, "w", encoding="utf-8", newline="\n") as f:
        f.write(text)


def _copy_case(name: str, dst: Path):
    src = CASE_DIR / name
    if not src.is_file():
        raise FileNotFoundError("缺少用例源文件: %s" % src)
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.copyfile(src, dst)


def prepare_root(base_dir=None, leaf="dep_chain_leaf_v1.at"):
    base = Path(base_dir) if base_dir else Path(tempfile.gettempdir())
    base.mkdir(parents=True, exist_ok=True)
    root = Path(tempfile.mkdtemp(prefix="at-m6-inc-", dir=str(base)))
    (root / "src").mkdir()
    (root / "build").mkdir()
    _copy_case(leaf, root / "src" / "dep_chain_leaf.at")
    _copy_case("dep_chain_mid.at", root / "src" / "dep_chain_mid.at")
    _copy_case("module_chain_app.at", root / "src" / "module_chain_app.at")
    return root


# 三模块 DAG（真实 atcli_engine.Node / Graph / Ctx）
def public_interface(path):
    """ATMODULE|1 的 HASH 记录整个源文件；除此以外的记录均保守纳入接口。"""
    raw = Path(path).read_bytes()
    if raw.startswith(b'ATMODULE|1\n') or raw.startswith(b'ATMODULE|1\r\n'):
        lines = raw.splitlines(keepends=True)
        raw = b''.join(line for line in lines if not line.startswith(b'HASH|'))
    return hashlib.sha256(raw).hexdigest()


def build_graph(cc: str, expected: str, runs: list):
    def compile_cmd(src, obj):
        return lambda ctx: [cc, "-c", src, "-out=" + obj]

    def verify_app(ctx):
        exe = ctx.p("build/app.exe")
        rc, out, err = ctx.run([exe], capture=True, timeout=60)
        text = (out or b"").decode("utf-8", "replace")
        runs.append(text.strip())
        lines = [line.rstrip() for line in text.splitlines() if line.strip()]
        if rc != 0:
            tail = (err or b"").decode("utf-8", "replace").strip().splitlines()
            return False, "app.exe rc=%d %s" % (rc, tail[-3:])
        if lines != [expected]:
            return False, "输出 %r != [%r]" % (lines, expected)
        return True, expected

    return eng.Graph([
        eng.Node(
            name="leaf",
            desc="编译叶子模块",
            inputs=[cc, 'src/dep_chain_leaf.at'],
            outputs=["src/dep_chain_leaf.obj", "src/dep_chain_leaf.obj.atmeta"],
            size_min=1,
            cmd=compile_cmd("src/dep_chain_leaf.at", "src/dep_chain_leaf.obj"),
        ),
        eng.Node(
            name="mid",
            desc="编译中间模块",
            deps=["leaf"],
            interface_deps={'leaf': ('src/dep_chain_leaf.obj.atmeta', public_interface)},
            inputs=[cc, 'src/dep_chain_mid.at', 'src/dep_chain_leaf.obj.atmeta'],
            outputs=["src/dep_chain_mid.obj", "src/dep_chain_mid.obj.atmeta"],
            size_min=1,
            cmd=compile_cmd("src/dep_chain_mid.at", "src/dep_chain_mid.obj"),
        ),
        eng.Node(
            name="app",
            desc="编译应用模块",
            deps=['mid'],
            interface_deps={'mid': ('src/dep_chain_mid.obj.atmeta', public_interface)},
            inputs=[cc, 'src/module_chain_app.at', 'src/dep_chain_mid.obj.atmeta'],
            outputs=["src/module_chain_app.obj", "src/module_chain_app.obj.atmeta"],
            size_min=1,
            cmd=compile_cmd("src/module_chain_app.at", "src/module_chain_app.obj"),
        ),
        eng.Node(
            name=LINK_NODE,
            desc="链接三模块",
            deps=["app", "mid", "leaf"],
            inputs=[cc, str(Path(cc).with_name('atl_rt.obj')), 'src/module_chain_app.obj',
                    'src/dep_chain_mid.obj', 'src/dep_chain_leaf.obj'],
            outputs=["build/app.exe"],
            size_min=4096,
            cmd=lambda ctx: [cc, "-link", "src/module_chain_app.obj",
                             "src/dep_chain_mid.obj", "src/dep_chain_leaf.obj",
                             "-out=build/app.exe"],
        ),
        eng.Node(
            name=VERIFY_NODE,
            desc="运行并精确比对输出",
            deps=[LINK_NODE],
            inputs=["build/app.exe"],
            cmd=None,
            verify=verify_app,
        ),
    ])


def _phase(res: dict) -> dict:
    rep = res["report"]
    executed = list(rep.get("executed", []))
    skipped = list(rep.get("skipped", []))
    failures = rep.get("failed", [])
    failed = [name for name, _ in failures]
    return {
        "ok": bool(res["ok"]),
        "executed": executed,
        "skipped": skipped,
        "failed": failed,
        "failed_why": {name: why for name, why in failures},
        **({"log_tail": res["log_tail"]} if failures else {}),
        "compile_executed": [n for n in executed if n in COMPILE_NODES],
        "link_executed": LINK_NODE in executed,
        "verify_executed": VERIFY_NODE in executed,
        "output": res["output"],
    }


# 单次构建
def build_once(root: Path, cc: str, expected: str) -> dict:
    old = eng.ROOT
    eng.ROOT = str(root)
    try:
        runs: list[str] = []
        graph = build_graph(cc, expected, runs)
        ctx = eng.Ctx()
        log = io.StringIO()
        with contextlib.redirect_stdout(log):
            ok, report = graph.build([VERIFY_NODE], ctx, jobs=1)
        if ok and not ctx.dry:
            ctx.save_state()
        return {
            "ok": ok,
            "report": report,
            "output": runs[-1] if runs else "",
            "log_tail": "\n".join(log.getvalue().splitlines()[-30:]),
        }
    finally:
        eng.ROOT = old


# 全流程
def run_incremental(cc: str, base_dir=None) -> dict:
    cc = str(Path(cc).resolve())
    root = prepare_root(base_dir, "dep_chain_leaf_v1.at")
    clean_root = None
    phases: dict[str, dict] = {}
    checks: dict[str, bool] = {}
    notes: list[str] = []

    try:
        phases["full_v1"] = _phase(build_once(root, cc, "VALUE=10"))
        checks["full_v1_ok"] = phases["full_v1"]["ok"]
        checks["full_v1_all_compiled"] = (
            set(phases["full_v1"]["compile_executed"]) == set(COMPILE_NODES))
        checks["full_v1_linked"] = phases["full_v1"]["link_executed"]
        checks["full_v1_output_10"] = phases["full_v1"]["output"] == "VALUE=10"

        phases["second"] = _phase(build_once(root, cc, "VALUE=10"))
        checks["second_ok"] = phases["second"]["ok"]
        checks["second_zero_compile"] = (
            phases["second"]["compile_executed"] == [] and
            not phases["second"]["link_executed"])
        checks["second_output_10"] = phases["second"]["output"] == "VALUE=10"

        _copy_case("dep_chain_leaf_v2.at", root / "src" / "dep_chain_leaf.at")
        phases["leaf_v2"] = _phase(build_once(root, cc, "VALUE=20"))
        checks["leaf_v2_ok"] = phases["leaf_v2"]["ok"]
        checks["leaf_v2_output_20"] = phases["leaf_v2"]["output"] == "VALUE=20"
        checks["leaf_v2_leaf_recompiled"] = "leaf" in phases["leaf_v2"]["compile_executed"]
        checks['leaf_v2_minimal'] = (phases['leaf_v2']['compile_executed'] == ['leaf']
                                     and phases['leaf_v2']['link_executed'])
        notes.append('叶子实现改变：' + ', '.join(phases['leaf_v2']['executed']))

        clean_root = prepare_root(base_dir, "dep_chain_leaf_v2.at")
        phases["clean_v2"] = _phase(build_once(clean_root, cc, "VALUE=20"))
        checks["clean_v2_ok"] = phases["clean_v2"]["ok"]
        checks["clean_v2_output_20"] = phases["clean_v2"]["output"] == "VALUE=20"
        checks["incremental_equals_clean"] = (
            phases["leaf_v2"]["output"] == phases["clean_v2"]["output"])

        checks['same_exe'] = (eng.file_fingerprint(root / 'build/app.exe') ==
                              eng.file_fingerprint(clean_root / 'build/app.exe'))

        # 公开接口增加：直接使用者必须重编；其自身的接口不变，隔一层不再失效。
        _copy_case('dep_chain_leaf_v3.at', root / 'src' / 'dep_chain_leaf.at')
        phases['interface_v3'] = _phase(build_once(root, cc, 'VALUE=20'))
        changed = phases['interface_v3']
        checks['interface_v3_ok'] = (changed['ok'] and changed['link_executed'] and
                                     changed['compile_executed'] == ['leaf', 'mid'])
        notes.append('叶子接口改变：' + ', '.join(changed['executed']))

        with open(root / "src" / "dep_chain_leaf.obj", "wb") as f:
            f.write(b"BROKEN-CACHE")
        phases["bad_product"] = _phase(build_once(root, cc, "VALUE=20"))
        checks["bad_product_ok"] = phases["bad_product"]["ok"]
        checks["bad_product_output_20"] = phases["bad_product"]["output"] == "VALUE=20"
        checks["bad_product_leaf_recompiled"] = (
            "leaf" in phases["bad_product"]["compile_executed"])

        state = root / ".atcache" / "state.json"
        _write(state, "{ this is not valid json")
        phases["bad_state"] = _phase(build_once(root, cc, "VALUE=20"))
        checks["bad_state_ok"] = phases["bad_state"]["ok"]
        checks["bad_state_output_20"] = phases["bad_state"]["output"] == "VALUE=20"
        checks["bad_state_all_compiled"] = (
            set(phases["bad_state"]["compile_executed"]) == set(COMPILE_NODES))
        checks["bad_state_linked"] = phases["bad_state"]["link_executed"]
    finally:
        # 不安装、不写仓库；失败时也保留 TEMP 现场供查看
        pass

    return {
        "cc": cc,
        "root": str(root),
        "clean_root": str(clean_root) if clean_root else None,
        "phases": phases,
        "checks": checks,
        "notes": notes,
        "ok": all(checks.values()),
    }


def main(argv=None) -> int:
    try:
        sys.stdout.reconfigure(encoding="utf-8")
    except (AttributeError, ValueError):
        pass
    parser = argparse.ArgumentParser(
        prog="module_incremental.py",
        description="M6 三模块链增量构建最小实测（TEMP 隔离）")
    parser.add_argument("--cc", default=None,
                        help="候选编译器；未指定时依次取 ATL_TEST_CC、仓库根 AT-V2.exe")
    parser.add_argument("--base-dir", default=None,
                        help="TEMP 隔离目录的父目录（默认系统 TEMP）")
    args = parser.parse_args(argv)

    try:
        cc = resolve_cc(args.cc)
        result = run_incremental(cc, base_dir=args.base_dir)
    except Exception as exc:
        print(json.dumps({"ok": False, "error": "%s: %s"
                          % (type(exc).__name__, exc)},
                         ensure_ascii=False, indent=2))
        return 2
    print(json.dumps(result, ensure_ascii=False, indent=2))
    return 0 if result["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
