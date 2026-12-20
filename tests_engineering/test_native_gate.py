#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""检查原生测试的用例筛选、编译、运行和断言。"""
import io
import json
import os
import shutil
import sys
import tempfile
import unittest

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
if REPO not in sys.path:
    sys.path.insert(0, REPO)

import run_tests_native as gate  # noqa: E402


# 假 subprocess: 不发真实进程, 按脚本返回 rc/stdout/stderr 并落盘产物

class FakeSH:
    """替代 gate.sh 的可调用对象。

    responses: 每步一个 (rc, stdout_text, stderr_text), 按调用顺序消费。
    同时模拟真实行为:
      · stdout 写入 out_path(编译器的 asm / 用例 stdout);
      · 命令行里的 `-out=...` 写入产物文件(obj/exe);
      · stderr 写入 err_path。
    """

    def __init__(self, responses):
        self.responses = list(responses)
        self.calls = []

    def __call__(self, cmd, cwd, timeout, out_path, err_path, stdin_path=None):
        self.calls.append(list(cmd))
        if not self.responses:
            raise AssertionError("FakeSH: 未预期的额外子进程: %r" % (cmd,))
        rc, stdout_text, stderr_text = self.responses.pop(0)
        for path, text in ((out_path, stdout_text), (err_path, stderr_text)):
            parent = os.path.dirname(path)
            if parent:
                os.makedirs(parent, exist_ok=True)
            with open(path, "wb") as fp:
                fp.write((text or "").encode("utf-8"))
        for arg in cmd:
            if isinstance(arg, str) and arg.startswith("-out="):
                with open(arg[len("-out="):], "wb") as fp:
                    fp.write(b"product")
        return rc, 0.0


class RunnerFixture(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="native_gate_test_")
        self.addCleanup(shutil.rmtree, self.root, True)
        self.td = os.path.join(self.root, "测试")
        self.out = os.path.join(self.root, "run")
        self.log = os.path.join(self.out, "_日志")
        os.makedirs(self.td)
        os.makedirs(self.log)

    def paths(self):
        return gate.GatePaths(
            root=self.root,
            td=self.td,
            compiler=os.path.join(self.root, "AT-V2.exe"),
            out=self.out,
            log=self.log,
        )

    def make_case(self, name, expected=(), body=""):
        lines = ["// 单元测试夹具"]
        lines += ["// 期望: " + e for e in expected]
        lines += [body or "类 T { 公开: 声明 测试(){ 返回值 0; }; };"]
        path = os.path.join(self.td, name + ".at")
        with io.open(path, "w", encoding="utf-8", newline="\n") as fp:
            fp.write("\n".join(lines) + "\n")
        return name + ".at"

    def run_case(self, filename, responses, strict=False, exact=False):
        fake = FakeSH(responses)
        runner = gate.CaseRunner(self.paths(), strict=strict, exact=exact,
                                 sh_func=fake)
        row, mark, msg = runner.run(filename)
        return row, mark, msg, fake


# 期望行解析 / 三种匹配模式

class MatcherTests(unittest.TestCase):
    def test_parse_expected_markers(self):
        text = "\n".join([
            "// 期望: a",
            "//期望: b",
            "#期望: c",
            '打印("x"); // 期望 d',
            "// 普通注释",
        ])
        self.assertEqual(gate.parse_expected_lines(text), ["a", "b", "c"])

    def test_partial_allows_unordered_subset(self):
        m = gate.match_output(["b", "a"], ["header", "a", "middle", "b"], gate.MODE_PARTIAL)
        self.assertTrue(m.ok, m)

    def test_partial_requires_duplicate_counts(self):
        m = gate.match_output(["a", "a"], ["a"], gate.MODE_PARTIAL)
        self.assertFalse(m.ok)
        self.assertEqual(m.missing_count, 1)
        self.assertEqual(m.missing, ("a",))

    def test_partial_allows_extra_actual_lines(self):
        m = gate.match_output(["a"], ["a", "noise", "noise2"], gate.MODE_PARTIAL)
        self.assertTrue(m.ok, m)

    def test_strict_requires_declared_order(self):
        m = gate.match_output(["PASS 78", "窗口创建=true"],
                              ["=== 输入状态查询 ===", "窗口创建=true", "PASS 78"],
                              gate.MODE_STRICT)
        self.assertFalse(m.ok)
        self.assertTrue(m.out_of_order)
        self.assertEqual(m.out_of_order, ("窗口创建=true",))

    def test_strict_ordered_with_extra_lines_ok(self):
        m = gate.match_output(["a", "b"], ["x", "a", "y", "b", "z"], gate.MODE_STRICT)
        self.assertTrue(m.ok, m)

    def test_exact_rejects_extra_lines(self):
        m = gate.match_output(["a", "b"], ["a", "b", "c"], gate.MODE_EXACT)
        self.assertFalse(m.ok)
        self.assertEqual(m.unexpected, ("c",))

    def test_exact_accepts_same_sequence(self):
        m = gate.match_output(["a", "b"], ["a", "b"], gate.MODE_EXACT)
        self.assertTrue(m.ok, m)

    def test_unknown_mode_rejected(self):
        with self.assertRaises(ValueError):
            gate.match_output([], [], "loose")


class JudgeOutputTests(unittest.TestCase):
    def test_no_assertion_nonempty_is_exit_only(self):
        j = gate.judge_output([], ["hello"], gate.MODE_PARTIAL)
        self.assertEqual(j.verdict, gate.PASS_EXIT_ONLY)

    def test_no_assertion_empty_is_still_exit_only(self):
        # 32/33/34 这类只 `引用.文件` 的编译夹具本来就零输出;
        j = gate.judge_output([], [], gate.MODE_PARTIAL)
        self.assertEqual(j.verdict, gate.PASS_EXIT_ONLY)
        self.assertIn("stdout 0 行", j.note)

    def test_no_assertion_strict_fails(self):
        j = gate.judge_output([], ["hello"], gate.MODE_STRICT)
        self.assertIn("严格模式", j.verdict)

    def test_expected_but_zero_output_fails(self):
        j = gate.judge_output(["hello"], [], gate.MODE_PARTIAL)
        self.assertTrue(j.verdict.startswith("零输出"))
        self.assertIn("零输出", j.verdict)

    def test_all_env_specific_is_empty_assertion_failure(self):
        j = gate.judge_output(["_atl_build.exe 完成"], ["whatever"], gate.MODE_PARTIAL)
        self.assertIn("断言集为空", j.verdict)
        self.assertEqual(j.ignored_env, 1)

    def test_env_specific_ignored_with_note(self):
        j = gate.judge_output(["hello", "_atl_build.exe done"], ["hello"],
                              gate.MODE_PARTIAL)
        self.assertEqual(j.verdict, gate.PASS)
        self.assertEqual(j.ignored_env, 1)
        self.assertIn("忽略环境相关期望 1 行", j.note)


class VerdictTests(unittest.TestCase):
    def test_negative_unexpected_success(self):
        v = gate.negative_verdict(0, 128, "", "包不存在")
        self.assertEqual(v, "负向契约不符(意外编译成功)")

    def test_negative_zero_asm_is_failure(self):
        v = gate.negative_verdict(0, 0, "", "包不存在")
        self.assertIn("无 asm", v)

    def test_negative_crash_is_not_a_clean_contract(self):
        v = gate.negative_verdict(0xC0000139, 0, "杂鱼: 包不存在", "包不存在")
        self.assertIn("崩溃", v)
        self.assertIn("0xC0000139", v)

    def test_negative_timeout(self):
        v = gate.negative_verdict(gate.TIMEOUT_CODE, 0, "", "包不存在")
        self.assertIn("超时", v)

    def test_negative_pass_with_keyword(self):
        v = gate.negative_verdict(1, 0, "杂鱼: 包不存在", "包不存在")
        self.assertEqual(v, gate.NEG_PASS)

    def test_negative_missing_keyword(self):
        v = gate.negative_verdict(1, 0, "别的错误", "包不存在")
        self.assertIn("缺关键字", v)
        self.assertIn("包不存在", v)

    def test_crash_detection_and_format(self):
        self.assertTrue(gate.is_crash(0xC0000139))
        self.assertTrue(gate.is_crash(0xFFFFFFFF))
        self.assertTrue(gate.is_crash(-11))
        self.assertFalse(gate.is_crash(0))
        self.assertFalse(gate.is_crash(1))
        self.assertFalse(gate.is_crash(gate.TIMEOUT_CODE))
        self.assertEqual(gate.format_exit_code(0xC0000139), "0xC0000139")

    def test_step_failure_distinguishes_crash_and_zero_product(self):
        self.assertIn("崩溃", gate.step_failure("编译", 0xC0000005, 0))
        self.assertIn("退出1", gate.step_failure("汇编", 1, 10))
        self.assertIn("无产物", gate.step_failure("链接", 0, 0))
        self.assertEqual(gate.step_failure("编译", 0, 10), "")

    def test_compute_exit_code(self):
        rows = [{"用例": "01_变量声明.at", "判定": gate.PASS},
                {"用例": "02_数据类型.at", "判定": gate.NEG_PASS},
                {"用例": "_demo_画面.at", "判定": "运行崩溃(0xC0000139)"},
                {"用例": "15_模块导入.at", "判定": "运行超时(>30s)"}]
        self.assertEqual(gate.compute_exit_code(rows), 0)
        rows.append({"用例": "03_运算符.at", "判定": "编译失败"})
        self.assertEqual(gate.compute_exit_code(rows), 1)

    def test_compute_exit_code_ignores_manual_and_interactive(self):
        rows = [{"用例": "_demo_gdi.at", "判定": "运行退出1"},
                {"用例": "20_输入与输出.at", "判定": "运行退出1"}]
        self.assertEqual(gate.compute_exit_code(rows), 0)

    def test_compute_exit_code_weak_pass_is_pass(self):
        rows = [{"用例": "32_v1数据结构.at", "判定": gate.PASS_EXIT_ONLY}]
        self.assertEqual(gate.compute_exit_code(rows), 0)


# 编译器环境变量 / 输出目录隔离

class ConfigTests(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="native_gate_cfg_")
        self.addCleanup(shutil.rmtree, self.root, True)

    def touch(self, *parts):
        path = os.path.join(self.root, *parts)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, "wb") as fp:
            fp.write(b"x")
        return path

    def test_resolve_compiler_default(self):
        cc = self.touch(gate.DEFAULT_CC_NAME)
        self.assertEqual(gate.resolve_compiler(root=self.root, env={}), cc)

    def test_resolve_compiler_env_override_relative_to_root(self):
        cc = self.touch("tools", "fake_cc.exe")
        got = gate.resolve_compiler(root=self.root,
                                    env={"ATL_TEST_CC": "tools/fake_cc.exe"})
        self.assertEqual(got, cc)

    def test_resolve_compiler_explicit_beats_env(self):
        explicit = self.touch("explicit.exe")
        self.touch("env.exe")
        got = gate.resolve_compiler(root=self.root, explicit=explicit,
                                    env={"ATL_TEST_CC": "env.exe"})
        self.assertEqual(got, explicit)

    def test_resolve_compiler_missing_raises(self):
        with self.assertRaises(gate.GateConfigError):
            gate.resolve_compiler(root=self.root, env={})

    def test_output_root_default_isolated_under_native_gate(self):
        got = gate.resolve_output_root(root=self.root, env={})
        self.assertEqual(got, os.path.join(self.root, "_T2", "_native_gate"))

    def test_output_root_env_override(self):
        target = os.path.join(self.root, "custom_out")
        got = gate.resolve_output_root(root=self.root,
                                       env={"ATL_TEST_OUT": target})
        self.assertEqual(got, os.path.abspath(target))

    def test_output_root_rejects_repo_root(self):
        with self.assertRaises(gate.GateConfigError):
            gate.resolve_output_root(root=self.root, explicit=self.root)

    def test_output_root_rejects_source_tree(self):
        with self.assertRaises(gate.GateConfigError):
            gate.resolve_output_root(root=self.root,
                                     explicit=os.path.join(self.root, "测试", "out"))

    def test_output_root_rejects_home(self):
        with self.assertRaises(gate.GateConfigError):
            gate.resolve_output_root(root=self.root,
                                     explicit=os.path.expanduser("~"))

    def test_make_run_dir_unique_and_marked(self):
        out_root = os.path.join(self.root, "_T2", "_native_gate")
        first = gate.make_run_dir(out_root, run_id="run")
        second = gate.make_run_dir(out_root, run_id="run")
        self.assertNotEqual(first, second)
        self.assertTrue(second.endswith("run_2"))
        marker = os.path.join(first, gate.RUN_MARKER)
        self.assertTrue(os.path.isfile(marker))
        with io.open(marker, encoding="utf-8") as fp:
            self.assertEqual(json.load(fp)["run_id"], "run")

    def test_make_run_dir_rejects_path_traversal(self):
        out_root = os.path.join(self.root, "out")
        with self.assertRaises(gate.GateConfigError):
            gate.make_run_dir(out_root, run_id="../escape")


# 删除边界 / 临时产物隔离归还

class SafetyTests(unittest.TestCase):
    def setUp(self):
        self.root = tempfile.mkdtemp(prefix="native_gate_safe_")
        self.addCleanup(shutil.rmtree, self.root, True)
        self.run_dir = os.path.join(self.root, "run")
        os.makedirs(self.run_dir)

    def test_safe_remove_inside_allowed_root(self):
        target = os.path.join(self.run_dir, "x.asm")
        with open(target, "wb") as fp:
            fp.write(b"x")
        self.assertTrue(gate.safe_remove(target, self.run_dir))
        self.assertFalse(os.path.exists(target))

    def test_safe_remove_refuses_outside(self):
        outside = os.path.join(self.root, "user.txt")
        with open(outside, "wb") as fp:
            fp.write(b"user")
        with self.assertRaises(gate.GateConfigError):
            gate.safe_remove(outside, self.run_dir)
        self.assertTrue(os.path.exists(outside))

    def test_safe_remove_refuses_root_itself(self):
        with self.assertRaises(gate.GateConfigError):
            gate.safe_remove(self.run_dir, self.run_dir)

    def test_quarantine_and_restore_roundtrip(self):
        pkg_dir = os.path.join(self.root, "_69atp_tmp")
        os.makedirs(pkg_dir)
        with io.open(os.path.join(pkg_dir, "a.txt"), "w", encoding="utf-8") as fp:
            fp.write("用户原内容")
        lock = os.path.join(self.root, "包.lock")
        with io.open(lock, "w", encoding="utf-8") as fp:
            fp.write("用户锁")

        rels = ["_69atp_tmp", "包.lock"]
        manifest = gate.quarantine_repo_temp(rels, self.root, self.run_dir)
        self.assertEqual(len(manifest), 2)
        self.assertFalse(os.path.exists(pkg_dir))
        self.assertFalse(os.path.exists(lock))
        self.assertTrue(os.path.isfile(
            os.path.join(self.run_dir, "_quarantine", "_69atp_tmp", "a.txt")))

        os.makedirs(pkg_dir)
        with io.open(os.path.join(pkg_dir, "new.txt"), "w", encoding="utf-8") as fp:
            fp.write("本次运行新建")
        with io.open(lock, "w", encoding="utf-8") as fp:
            fp.write("本次运行新建")

        restored = gate.cleanup_and_restore_repo_temp(rels, self.root,
                                                      self.run_dir, manifest)
        self.assertEqual(restored, 2)
        self.assertFalse(os.path.exists(os.path.join(pkg_dir, "new.txt")))
        with io.open(os.path.join(pkg_dir, "a.txt"), encoding="utf-8") as fp:
            self.assertEqual(fp.read(), "用户原内容")
        with io.open(lock, encoding="utf-8") as fp:
            self.assertEqual(fp.read(), "用户锁")

    def test_quarantine_skips_path_outside_repo(self):
        outside = os.path.join(os.path.dirname(self.root), "outside_should_stay.txt")
        with io.open(outside, "w", encoding="utf-8") as fp:
            fp.write("keep")
        try:
            manifest = gate.quarantine_repo_temp(["../outside_should_stay.txt"],
                                                 self.root, self.run_dir)
            self.assertEqual(manifest, [])
            self.assertTrue(os.path.exists(outside))
        finally:
            if os.path.exists(outside):
                os.remove(outside)


# CaseRunner 全链路(假编译器)

class CaseRunnerTests(RunnerFixture):
    def _ok_responses(self, run_stdout="", run_rc=0):
        # 编译(stdout=asm) -> -obj(-out=obj) -> -link(-out=exe) -> 运行
        return [(0, "asm-bytes", ""),
                (0, "", ""),
                (0, "", ""),
                (run_rc, run_stdout, "")]

    def test_positive_pass(self):
        f = self.make_case("90_ok", ["hello"])
        row, mark, _, fake = self.run_case(f, self._ok_responses("hello\nworld\n"))
        self.assertEqual(row["判定"], gate.PASS)
        self.assertEqual(mark, "OK  ")
        self.assertEqual(len(fake.calls), 4)

    def test_positive_zero_output_fails(self):
        f = self.make_case("90_zero", ["hello"])
        row, mark, _, _ = self.run_case(f, self._ok_responses(""))
        self.assertTrue(row["判定"].startswith("零输出"), row)
        self.assertEqual(mark, "!!  ")

    def test_positive_no_assertion_weak_pass(self):
        f = self.make_case("90_weak", [])
        row, mark, _, _ = self.run_case(f, self._ok_responses("hello\n"))
        self.assertEqual(row["判定"], gate.PASS_EXIT_ONLY)

    def test_positive_no_assertion_strict_fails(self):
        f = self.make_case("90_weak", [])
        row, mark, _, _ = self.run_case(f, self._ok_responses("hello\n"), strict=True)
        self.assertIn("严格模式", row["判定"])
        self.assertEqual(mark, "!!  ")

    def test_run_crash_verdict(self):
        f = self.make_case("90_crash", ["hello"])
        responses = self._ok_responses("")
        responses[-1] = (0xC0000139, "", "")
        row, mark, _, _ = self.run_case(f, responses)
        self.assertEqual(row["判定"], "运行崩溃(0xC0000139)")
        self.assertEqual(mark, "!!  ")

    def test_run_nonzero_verdict(self):
        f = self.make_case("90_exit", ["hello"])
        responses = self._ok_responses("")
        responses[-1] = (3, "", "")
        row, _, _, _ = self.run_case(f, responses)
        self.assertEqual(row["判定"], "运行退出3")

    def test_compile_crash_verdict(self):
        f = self.make_case("90_cccrash", ["hello"])
        row, _, _, _ = self.run_case(f, [(0xC0000005, "", ""), (0, "", ""),
                                         (0, "", ""), (0, "", "")])
        self.assertEqual(row["判定"], "编译崩溃(0xC0000005)")

    def test_negative_unexpected_success_stops_before_link(self):
        f = self.make_case("68_包管理_缺包", [])
        row, mark, _, fake = self.run_case(f, [(0, "asm-bytes", "")])
        self.assertEqual(row["判定"], "负向契约不符(意外编译成功)")
        self.assertEqual(len(fake.calls), 1)   # 不应继续 -obj/-link/运行
        self.assertEqual(gate.compute_exit_code([row]), 1)

    def test_negative_pass_with_keyword(self):
        f = self.make_case("68_包管理_缺包", [])
        row, mark, _, fake = self.run_case(f, [(1, "", "杂鱼: 包不存在")])
        self.assertEqual(row["判定"], gate.NEG_PASS)
        self.assertEqual(mark, "--")
        self.assertEqual(len(fake.calls), 1)

    def test_negative_crash(self):
        f = self.make_case("68_包管理_缺包", [])
        row, _, _, _ = self.run_case(f, [(0xC0000139, "", "")])
        self.assertIn("负向契约不符(编译崩溃", row["判定"])

    def test_strict_order_via_runner(self):
        f = self.make_case("91_order", ["PASS 91", "窗口创建=true"])
        out = "=== 输入 ===\n窗口创建=true\nPASS 91\n"
        row_partial, _, _, _ = self.run_case(f, self._ok_responses(out))
        self.assertEqual(row_partial["判定"], gate.PASS)
        row_strict, _, _, _ = self.run_case(f, self._ok_responses(out), strict=True)
        self.assertEqual(row_strict["判定"], "输出不符(顺序不符)")

    def test_duplicate_shortfall_via_runner(self):
        f = self.make_case("92_dup", ["x", "x"])
        row, _, _, _ = self.run_case(f, self._ok_responses("x\n"))
        self.assertEqual(row["判定"], "输出不符(缺 1 行)")

    def test_exact_rejects_extra_output(self):
        f = self.make_case("93_exact", ["x"])
        row, _, _, _ = self.run_case(f, self._ok_responses("x\nnoise\n"), exact=True)
        self.assertIn("严格模式: 多 1 行", row["判定"])

    def test_timeout_retry_success(self):
        f = self.make_case("94_retry", ["hello"])
        responses = self._ok_responses("hello\n")
        responses[3] = (gate.TIMEOUT_CODE, "", "")
        responses.append((0, "hello\n", ""))
        row, _, _, fake = self.run_case(f, responses)
        self.assertEqual(row["判定"], gate.PASS)
        self.assertEqual(row.get("重试"), 1)
        self.assertEqual(len(fake.calls), 5)

    def test_manual_case_failure_does_not_fail_gate(self):
        f = self.make_case("_demo_x", ["hello"])
        row, mark, _, _ = self.run_case(f, self._ok_responses(""))
        self.assertTrue(row["判定"].startswith("零输出"))
        self.assertEqual(mark, "--")
        self.assertEqual(gate.compute_exit_code([row]), 0)

    def test_extra_obj_rule_does_not_touch_real_repo(self):
        f = self.make_case("95_gl", ["hello"], body="// GL. 触发 atl_gl.obj\n类 T { };")
        row, _, _, fake = self.run_case(f, self._ok_responses("hello\n"))
        self.assertIn("atl_gl.obj", row["附加obj"])
        self.assertEqual(row["判定"], gate.PASS)
        self.assertTrue(any("-link" in call for call in fake.calls))


if __name__ == "__main__":
    unittest.main(verbosity=2)
