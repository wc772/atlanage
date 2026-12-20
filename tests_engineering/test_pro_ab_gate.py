#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""检查普通模式与 -pro 的结果比较及失败处理。"""
import contextlib
import hashlib
import importlib.util
import io
import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from concurrent.futures import ThreadPoolExecutor
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
ROOT = os.path.dirname(HERE)
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)

GATE_PATH = os.path.join(ROOT, "_r_pro_ab.py")
CC_PATH = os.path.abspath(os.environ.get("ATL_TEST_CC") or os.path.join(ROOT, "AT-V2.exe"))
CC_PRESENT = os.path.isfile(CC_PATH) and os.path.getsize(CC_PATH) > 0
CONFLICT_MARK = "atlanage: -pro 不能与 -nofastfn/-fastotc/-Flash= 同时使用"


def _load_gate():
    spec = importlib.util.spec_from_file_location("pro_ab_under_test", GATE_PATH)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


gate = _load_gate()


def _spec(rc=0, output="", err=None, artifact=True):
    """FakeRunner 的一步观测。artifact=True 写 b'MZ'，bytes 写原内容，False 不写。"""
    return {"rc": rc, "output": output, "err": err, "artifact": artifact}


class FakeRunner:
    """替代 _r_pro_ab.run：按编译侧/运行侧返回预设观测并落盘产物。"""

    def __init__(self, compile_results, run_results):
        self.compile_results = dict(compile_results)
        self.run_results = dict(run_results)
        self.calls = []

    @staticmethod
    def _key(cmd):
        if "-exe" in cmd:
            flag = next((f for f in gate.CONFLICT_FLAGS if f in cmd), None)
            if flag:
                return "conflict:" + flag
            return "pro" if "-pro" in cmd else "np"
        return "pro" if os.path.basename(cmd[0]).lower().endswith("_pro.exe") else "np"

    @staticmethod
    def _out_path(cmd):
        for arg in cmd:
            if isinstance(arg, str) and arg.startswith("-out="):
                return arg[len("-out="):]
        return None

    def __call__(self, cmd, cwd, timeout, stdin_path=None):
        cmd = list(cmd)
        self.calls.append((cmd, cwd, timeout, stdin_path))
        key = self._key(cmd)
        if "-exe" in cmd:
            target = self.compile_results.get(key)
            if target is None:
                target = self.compile_results.get("default", _spec())
            out = self._out_path(cmd)
            artifact = target.get("artifact", True)
            if out and artifact is not False:
                parent = os.path.dirname(out)
                if parent:
                    os.makedirs(parent, exist_ok=True)
                data = artifact if isinstance(artifact, (bytes, bytearray)) else b"MZ"
                with open(out, "wb") as fp:
                    fp.write(bytes(data))
            text = (target.get("output") or "").replace("{out}", out or "") \
                .replace("{cwd}", cwd or "")
            return target.get("rc"), text.encode("utf-8"), target.get("err")
        target = self.run_results.get(key)
        if target is None:
            target = self.run_results.get("default", _spec())
        exe = cmd[0]
        text = (target.get("output") or "").replace("{exe}", exe) \
            .replace("{cwd}", cwd or "")
        return target.get("rc"), text.encode("utf-8"), target.get("err")


class UnitBase(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="pro_ab_unit_")
        self.addCleanup(shutil.rmtree, self.tmp, True)
        self.case_dir = os.path.join(self.tmp, "case")
        os.makedirs(self.case_dir)

    def source(self, text, name="fake.at"):
        path = os.path.join(self.tmp, name)
        with open(path, "w", encoding="utf-8", newline="\n") as fp:
            fp.write(text)
        return path

    def ctx(self, compile_results, run_results, run_dir=None):
        return gate.GateContext(
            cc=os.path.join(self.tmp, "fake-cc.exe"),
            root=ROOT,
            run_dir=run_dir or self.tmp,
            stdin_path=None,
            runner=FakeRunner(compile_results, run_results),
        )


# 契约层

class ResolveCompilerTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="pro_ab_cc_")
        self.addCleanup(shutil.rmtree, self.tmp, True)

    def make(self, rel, data=b"MZ"):
        path = os.path.join(self.tmp, rel)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as fp:
            fp.write(data)
        return path

    def test_default_env_and_explicit_precedence(self):
        default = self.make("AT-V2.exe")
        env_cc = self.make("env-cand.exe")
        cli_cc = self.make("cli-cand.exe")

        self.assertEqual(gate.resolve_compiler(self.tmp, {}, None), default)
        self.assertEqual(gate.resolve_compiler(self.tmp, {"ATL_TEST_CC": "env-cand.exe"}, None),
                         env_cc)
        self.assertEqual(gate.resolve_compiler(self.tmp, {"ATL_TEST_CC": env_cc},
                                               "cli-cand.exe"), cli_cc)

    def test_missing_and_empty_compiler_are_config_errors(self):
        with self.assertRaises(gate.GateConfigError):
            gate.resolve_compiler(self.tmp, {}, "no-such.exe")
        empty = self.make("empty.exe", b"")
        with self.assertRaises(gate.GateConfigError):
            gate.resolve_compiler(self.tmp, {"ATL_TEST_CC": empty}, None)


class ArgsTests(unittest.TestCase):
    def test_parse_known_flags(self):
        opts = gate.parse_args(["--cc", "c.exe", "--all", "--list"])
        self.assertTrue(opts.all and opts.listing)
        self.assertEqual(opts.cc, "c.exe")

        opts = gate.parse_args(["--cc=c.exe", "a.at"])
        self.assertEqual(opts.cc, "c.exe")
        self.assertEqual(opts.positionals, ["a.at"])

    def test_bad_combinations_are_rejected(self):
        for argv in (["--cc"], ["--cc="], ["--all", "a.at"], ["--unknown"]):
            with self.subTest(argv=argv):
                with self.assertRaises(gate.GateConfigError):
                    gate.parse_args(argv)


class RunDirTests(unittest.TestCase):
    def test_run_dirs_are_unique_and_absolute(self):
        root = tempfile.mkdtemp(prefix="pro_ab_runs_")
        self.addCleanup(shutil.rmtree, root, True)
        first = gate.make_run_dir(root)
        second = gate.make_run_dir(root)
        self.assertTrue(os.path.isabs(first) and os.path.isabs(second))
        self.assertNotEqual(os.path.normcase(first), os.path.normcase(second))
        self.assertTrue(os.path.isdir(first) and os.path.isdir(second))


class NormalizeTests(UnitBase):
    def test_product_paths_are_normalized_regardless_of_run_dir(self):
        ctx = gate.GateContext(cc="x", root=ROOT, run_dir=self.tmp)
        np_exe = os.path.join(self.tmp, "case", "f_np.exe")
        pro_exe = os.path.join(self.tmp, "case", "f_pro.exe")
        text = "程序名: %s\n参数[0] = %s\n" % (np_exe, pro_exe)
        norm = gate.normalize_text("21_类型转换与参数", text,
                                   gate.path_replacements(ctx, np_exe, pro_exe))
        self.assertEqual(norm, "程序名: <bin>\n参数[0] = <bin>\n")

    def test_memory_address_normalization(self):
        text = "可执行内存地址: 0x<内存:159907840>\n"
        norm = gate.normalize_text("24_综合示例_系统编程", text)
        self.assertEqual(norm, "可执行内存地址: 0x<内存:<addr>>\n")


class CompareTests(UnitBase):
    def compare(self, source, compile_results, run_results):
        path = self.source(source)
        ctx = self.ctx(compile_results, run_results)
        return gate.compare_one(ctx, path, "fake", self.case_dir)

    def test_normal_pass(self):
        status, detail = self.compare(
            "打印(1);\n",
            {"np": _spec(), "pro": _spec()},
            {"np": _spec(output="same\n"), "pro": _spec(output="same\n")})
        self.assertEqual(status, "PASS", detail)

    def test_independent_expectation_mismatch_is_red_even_when_ab_equal(self):
        status, detail = self.compare(
            "// 期望: 正确值\n打印(1);\n",
            {"np": _spec(), "pro": _spec()},
            {"np": _spec(output="错误值\n"), "pro": _spec(output="错误值\n")})
        self.assertEqual(status, "FAIL")
        self.assertIn("独立期望", detail)

    def test_declared_expectation_is_checked_per_side(self):
        status, detail = self.compare(
            "// 期望: ok\n打印(1);\n",
            {"np": _spec(), "pro": _spec()},
            {"np": _spec(output="ok\n"), "pro": _spec(output="bad\n")})
        self.assertEqual(status, "FAIL")
        self.assertIn("独立期望", detail)

    def test_both_compile_fail_is_red(self):
        status, detail = self.compare(
            "打印(1);\n",
            {"np": _spec(rc=1, artifact=False), "pro": _spec(rc=1, artifact=False)},
            {})
        self.assertEqual(status, "FAIL")
        self.assertIn("编译失败", detail)

    def test_both_compile_timeout_is_red(self):
        status, detail = self.compare(
            "打印(1);\n",
            {"np": _spec(rc=None, err="timeout", artifact=False),
             "pro": _spec(rc=None, err="timeout", artifact=False)},
            {})
        self.assertEqual(status, "FAIL")
        self.assertIn("编译超时", detail)

    def test_one_compile_fail_is_red(self):
        status, detail = self.compare(
            "打印(1);\n",
            {"np": _spec(), "pro": _spec(rc=1, artifact=False)},
            {})
        self.assertEqual(status, "FAIL")
        self.assertIn("pro_rc=1", detail)

    def test_both_run_timeout_is_red(self):
        status, detail = self.compare(
            "打印(1);\n",
            {"np": _spec(), "pro": _spec()},
            {"np": _spec(rc=None, err="timeout"), "pro": _spec(rc=None, err="timeout")})
        self.assertEqual(status, "FAIL")
        self.assertIn("运行超时", detail)

    def test_one_run_timeout_is_red(self):
        status, detail = self.compare(
            "打印(1);\n",
            {"np": _spec(), "pro": _spec()},
            {"np": _spec(rc=None, err="timeout"), "pro": _spec(output="x\n")})
        self.assertEqual(status, "FAIL")
        self.assertIn("运行超时", detail)

    def test_both_run_nonzero_is_red(self):
        status, detail = self.compare(
            "打印(1);\n",
            {"np": _spec(), "pro": _spec()},
            {"np": _spec(rc=7, output="same\n"), "pro": _spec(rc=7, output="same\n")})
        self.assertEqual(status, "FAIL")
        self.assertIn("运行退出非零", detail)

    def test_crash_is_red(self):
        status, detail = self.compare(
            "打印(1);\n",
            {"np": _spec(), "pro": _spec()},
            {"np": _spec(rc=0xC0000005), "pro": _spec(rc=0xC0000005)})
        self.assertEqual(status, "FAIL")
        self.assertIn("运行崩溃", detail)

    def test_missing_artifact_is_red(self):
        status, detail = self.compare(
            "打印(1);\n",
            {"np": _spec(), "pro": _spec(artifact=False)},
            {})
        self.assertEqual(status, "FAIL")
        self.assertIn("未产物", detail)

    def test_zero_byte_artifact_is_red(self):
        status, detail = self.compare(
            "打印(1);\n",
            {"np": _spec(), "pro": _spec(artifact=b"")},
            {})
        self.assertEqual(status, "FAIL")
        self.assertIn("未产物", detail)

    def test_stdout_mismatch_is_red(self):
        status, detail = self.compare(
            "打印(1);\n",
            {"np": _spec(), "pro": _spec()},
            {"np": _spec(output="a\n"), "pro": _spec(output="b\n")})
        self.assertEqual(status, "FAIL")
        self.assertIn("不一致", detail)

    def test_no_declared_expectation_keeps_exit_only_compatibility(self):
        status, detail = self.compare(
            "打印(1);\n",
            {"np": _spec(), "pro": _spec()},
            {"np": _spec(output="same\n"), "pro": _spec(output="same\n")})
        self.assertEqual(status, "PASS", detail)

    def test_pro_fixture_table_is_an_independent_oracle(self):
        pro_dir = os.path.join(self.tmp, "pro")
        os.makedirs(pro_dir)
        path = os.path.join(pro_dir, "p1_常量折叠.at")
        with open(path, "w", encoding="utf-8", newline="\n") as fp:
            fp.write("打印(1);\n")
        ctx = self.ctx({"np": _spec(), "pro": _spec()},
                       {"np": _spec(output="错误\n"), "pro": _spec(output="错误\n")})
        with mock.patch.object(gate, "PRO", pro_dir):
            status, detail = gate.compare_one(ctx, path, "p1_常量折叠", self.case_dir)
        self.assertEqual(status, "FAIL")
        self.assertIn("独立期望", detail)

    def test_product_paths_in_stdout_are_normalized(self):
        status, detail = self.compare(
            "打印(1);\n",
            {"np": _spec(), "pro": _spec()},
            {"np": _spec(output="程序名: {exe}\n"),
             "pro": _spec(output="程序名: {exe}\n")})
        self.assertEqual(status, "PASS", detail)


class ConflictTests(UnitBase):
    def ctx(self, compile_results):
        return gate.GateContext(cc="fake", root=ROOT, run_dir=self.tmp,
                                runner=FakeRunner(compile_results, {}))

    def good(self):
        return {"np": _spec(), "pro": _spec()}

    def test_conflict_pass(self):
        results = self.good()
        for flag in gate.CONFLICT_FLAGS:
            results["conflict:" + flag] = _spec(rc=1, output=CONFLICT_MARK + "\n",
                                                artifact=False)
        status, detail = gate.run_conflict(self.ctx(results))
        self.assertEqual(status, "PASS", detail)

    def test_conflict_wrong_rc_is_red(self):
        results = self.good()
        for flag in gate.CONFLICT_FLAGS:
            results["conflict:" + flag] = _spec(rc=0, output=CONFLICT_MARK,
                                                artifact=False)
        status, detail = gate.run_conflict(self.ctx(results))
        self.assertEqual(status, "FAIL")
        self.assertIn("rc=0", detail)

    def test_conflict_artifact_is_red(self):
        results = self.good()
        for flag in gate.CONFLICT_FLAGS:
            results["conflict:" + flag] = _spec(rc=1, output=CONFLICT_MARK,
                                                artifact=True)
        status, detail = gate.run_conflict(self.ctx(results))
        self.assertEqual(status, "FAIL")
        self.assertIn("不应产物", detail)

    def test_conflict_missing_message_is_red(self):
        results = self.good()
        for flag in gate.CONFLICT_FLAGS:
            results["conflict:" + flag] = _spec(rc=1, output="boom",
                                                artifact=False)
        status, detail = gate.run_conflict(self.ctx(results))
        self.assertEqual(status, "FAIL")
        self.assertIn("缺少提示", detail)

    def test_conflict_timeout_is_red(self):
        results = self.good()
        for flag in gate.CONFLICT_FLAGS:
            results["conflict:" + flag] = _spec(rc=None, err="timeout",
                                                artifact=False)
        status, detail = gate.run_conflict(self.ctx(results))
        self.assertEqual(status, "FAIL")
        self.assertIn("超时", detail)

    def test_broken_probe_is_red(self):
        status, detail = gate.run_conflict(self.ctx({"np": _spec(rc=1, artifact=False),
                                                     "pro": _spec()}))
        self.assertEqual(status, "FAIL")
        self.assertIn("冲突探针", detail)


# 选择 / CLI：空选择必须 rc=2

class SelectionTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.mkdtemp(prefix="pro_ab_selection_")
        self.addCleanup(shutil.rmtree, self.tmp, True)

    def test_default_empty_selection_is_rc2(self):
        empty = tempfile.mkdtemp(prefix="pro_ab_empty_")
        self.addCleanup(shutil.rmtree, empty, True)
        err = io.StringIO()
        with mock.patch.object(gate, "PRO", empty), \
                contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(gate.main([]), 2)
        self.assertIn("无可运行的夹具", err.getvalue())

    def test_all_empty_selection_is_rc2(self):
        empty = tempfile.mkdtemp(prefix="pro_ab_empty_")
        self.addCleanup(shutil.rmtree, empty, True)
        err = io.StringIO()
        with mock.patch.object(gate, "TD", empty), \
                contextlib.redirect_stderr(err), contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(gate.main(["--all"]), 2)
        self.assertIn("选择为空", err.getvalue())

    def test_missing_positional_is_rc2(self):
        err = io.StringIO()
        with contextlib.redirect_stderr(err):
            self.assertEqual(gate.main(["no-such-fixture.at"]), 2)
        self.assertIn("夹具不存在", err.getvalue())

    def test_bad_compiler_is_rc2_and_not_traceback(self):
        err = io.StringIO()
        out = io.StringIO()
        with contextlib.redirect_stderr(err), contextlib.redirect_stdout(out):
            self.assertEqual(gate.main(["--cc", "no-such-cc.exe",
                                        "测试/pro/p1_常量折叠.at"]), 2)
        text = err.getvalue() + out.getvalue()
        self.assertIn("编译器不存在", text)
        self.assertNotIn("Traceback", text)

    def test_full_case_list_is_nonempty_and_excludes_known_groups(self):
        cases = gate.full_cases()
        self.assertTrue(cases)
        bases = {base for _path, base in cases}
        self.assertFalse(bases & gate.NEGATIVE)
        self.assertFalse(any(base.startswith(gate.SKIP_PREFIX) for base in bases))
        self.assertNotIn("11_网络操作", bases)

    def test_list_does_not_need_a_compiler(self):
        out = io.StringIO()
        with mock.patch.object(gate, "resolve_compiler",
                               side_effect=AssertionError("--list 不应解析编译器")), \
                contextlib.redirect_stdout(out):
            self.assertEqual(gate.main(["--list"]), 0)
        self.assertIn("全文用例:", out.getvalue())

    def test_conflict_failure_cannot_be_counted_as_pass(self):
        fixture = os.path.join(gate.PRO, "p1_常量折叠.at")
        self.assertTrue(os.path.isfile(fixture))
        out = io.StringIO()
        with mock.patch.object(gate, "resolve_compiler", return_value="fake-cc.exe"), \
                mock.patch.object(gate, "make_run_dir", return_value=self.tmp), \
                mock.patch.object(gate, "prepare_stdin", return_value=None), \
                mock.patch.object(gate, "compare_one", return_value=("PASS", "")), \
                mock.patch.object(gate, "run_conflict",
                                  return_value=("FAIL", "冲突探针坏了")), \
                contextlib.redirect_stdout(out):
            self.assertEqual(gate.main([fixture]), 1)
        text = out.getvalue()
        self.assertIn("conflict case FAIL", text)
        self.assertIn("FAIL: 1", text)


# 集成层：真实编译器 + 默认 pro 套件

def _run_gate(args, env_extra=None, timeout=300):
    env = os.environ.copy()
    env["ATL_TEST_CC"] = CC_PATH
    env["PYTHONIOENCODING"] = "utf-8"
    if env_extra:
        env.update(env_extra)
    return subprocess.run(
        [sys.executable, GATE_PATH] + list(args),
        cwd=ROOT, env=env, stdin=subprocess.DEVNULL,
        capture_output=True, text=True, encoding="utf-8", errors="replace",
        timeout=timeout)


def _run_dir_from(stdout):
    match = re.search(r"^运行目录: (.+)$", stdout, re.MULTILINE)
    return match.group(1).strip() if match else None


def _safe_rmtree(path):
    if not path:
        return
    root = os.path.abspath(gate.OUT_ROOT)
    target = os.path.abspath(path)
    try:
        inside = os.path.normcase(os.path.commonpath([root, target])) == \
            os.path.normcase(root)
    except ValueError:
        inside = False
    if inside and os.path.normcase(target) != os.path.normcase(root):
        shutil.rmtree(target, ignore_errors=True)


def _snapshot(path):
    snap = {}
    for base, _dirs, files in os.walk(path):
        for name in files:
            full = os.path.join(base, name)
            rel = os.path.relpath(full, path)
            with open(full, "rb") as fp:
                snap[rel] = (os.path.getsize(full), hashlib.sha256(fp.read()).hexdigest())
    return snap


def _paired_outputs(run_dir):
    hits = []
    for base, _dirs, files in os.walk(run_dir):
        if any(f.endswith("_np.exe") and f[:-7] + "_pro.exe" in files for f in files):
            hits.append(base)
    return hits


@unittest.skipUnless(CC_PRESENT, "仓库根缺少可用编译器 AT-V2.exe")
class IntegrationTests(unittest.TestCase):
    def test_default_pro_suite_is_green_and_does_not_touch_user_data(self):
        pro_before = _snapshot(gate.PRO)
        root_obj = os.path.join(ROOT, "_b7_exe_tmp.obj")
        root_obj_before = None
        if os.path.isfile(root_obj):
            with open(root_obj, "rb") as fp:
                root_obj_before = hashlib.sha256(fp.read()).hexdigest()

        proc = _run_gate([], timeout=300)
        out = proc.stdout + proc.stderr
        self.assertEqual(proc.returncode, 0, out[-3000:])
        self.assertIn("全部 A/B 一致", proc.stdout)
        self.assertIn("conflict case OK", proc.stdout)
        self.assertNotIn("A/B FAIL", proc.stdout)
        self.assertNotIn("Traceback", proc.stderr)

        run_dir = _run_dir_from(proc.stdout)
        self.assertTrue(run_dir and os.path.isdir(run_dir), proc.stdout[-2000:])
        self.addCleanup(_safe_rmtree, run_dir)
        self.assertTrue(os.path.normcase(os.path.commonpath(
            [os.path.abspath(gate.OUT_ROOT), os.path.abspath(run_dir)])) ==
            os.path.normcase(os.path.abspath(gate.OUT_ROOT)))
        self.assertNotIn(os.path.normcase(os.path.join(ROOT, "测试")),
                         os.path.normcase(run_dir))
        self.assertTrue(_paired_outputs(run_dir), "run 目录里没有 成对的 A/B产物")

        self.assertEqual(_snapshot(gate.PRO), pro_before, "门禁改动了测试/pro 用户数据")
        if root_obj_before is not None:
            with open(root_obj, "rb") as fp:
                self.assertEqual(hashlib.sha256(fp.read()).hexdigest(),
                                 root_obj_before,
                                 "门禁改写了仓库根的 _b7_exe_tmp.obj")
        else:
            self.assertFalse(os.path.exists(root_obj),
                             "门禁在仓库根创建了 _b7_exe_tmp.obj")

    def test_two_processes_get_distinct_run_dirs_and_do_not_collide(self):
        fixture = os.path.join(gate.PRO, "p1_常量折叠.at")
        self.assertTrue(os.path.isfile(fixture))

        def one(_):
            return _run_gate([fixture], timeout=120)

        with ThreadPoolExecutor(max_workers=2) as pool:
            procs = list(pool.map(one, range(2)))
        for proc in procs:
            self.assertEqual(proc.returncode, 0,
                             (proc.stdout + proc.stderr)[-3000:])
            self.assertIn("全部 A/B 一致: 1 个夹具", proc.stdout)
        dirs = [_run_dir_from(proc.stdout) for proc in procs]
        for path in dirs:
            self.assertTrue(path and os.path.isdir(path), dirs)
            self.addCleanup(_safe_rmtree, path)
            self.assertTrue(_paired_outputs(path), "并发运行没有独立的 A/B产物")
        self.assertNotEqual(os.path.normcase(dirs[0]), os.path.normcase(dirs[1]))

    def test_cc_flag_and_atl_test_cc_select_the_candidate(self):
        fixture = os.path.join(gate.PRO, "p1_常量折叠.at")
        proc = _run_gate(["--cc", CC_PATH, fixture], timeout=120)
        self.assertEqual(proc.returncode, 0, (proc.stdout + proc.stderr)[-3000:])
        path = _run_dir_from(proc.stdout)
        self.addCleanup(_safe_rmtree, path)

        proc2 = _run_gate([fixture], env_extra={"ATL_TEST_CC": CC_PATH}, timeout=120)
        self.assertEqual(proc2.returncode, 0, (proc2.stdout + proc2.stderr)[-3000:])
        path2 = _run_dir_from(proc2.stdout)
        self.addCleanup(_safe_rmtree, path2)
        self.assertNotEqual(os.path.normcase(path), os.path.normcase(path2))

    def test_missing_compiler_is_a_clean_config_error(self):
        proc = _run_gate(["--cc", "no-such-compiler.exe",
                          os.path.join(gate.PRO, "p1_常量折叠.at")], timeout=60)
        text = proc.stdout + proc.stderr
        self.assertEqual(proc.returncode, 2, text[-2000:])
        self.assertIn("编译器不存在", text)
        self.assertNotIn("Traceback", text)


if __name__ == "__main__":
    unittest.main()
