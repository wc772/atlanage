#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""检查原生测试的输入完整性、进程隔离和结果判定。"""
import contextlib
import hashlib
import io
import os
import re
import shutil
import stat
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
if REPO not in sys.path:
    sys.path.insert(0, REPO)

import run_tests_native as gate  # noqa: E402


# 小工具

def write_file(path, data, encoding=None, newline=None):
    parent = os.path.dirname(path)
    if parent:
        os.makedirs(parent, exist_ok=True)
    if isinstance(data, bytes):
        with open(path, "wb") as fp:
            fp.write(data)
    else:
        with io.open(path, "w", encoding=encoding or "utf-8", newline=newline) as fp:
            fp.write(data)
    return path


def read_file(path):
    with io.open(path, encoding="utf-8", errors="replace") as fp:
        return fp.read()


def tree_snapshot(root):
    """相对路径 -> (是否目录, 大小, sha256); 只用于小目录(测试夹具)。"""
    snap = {}
    if not os.path.isdir(root):
        return snap
    for base, dirs, files in os.walk(root):
        for name in dirs:
            rel = os.path.relpath(os.path.join(base, name), root)
            snap[rel] = ("dir", 0, "")
        for name in files:
            p = os.path.join(base, name)
            rel = os.path.relpath(p, root)
            with open(p, "rb") as fp:
                digest = hashlib.sha256(fp.read()).hexdigest()
            snap[rel] = ("file", os.path.getsize(p), digest)
    return snap


class FakeRunner:
    """模拟用例执行器，返回预设结果并记录调用。"""

    instances = []

    def __init__(self, verdicts=None, behavior=None, raises=None,
                 paths=None, strict=False, exact=False, sh_func=None):
        self.paths = paths
        self.calls = []
        self.verdicts = dict(verdicts or {})
        self.behavior = behavior
        self.raises = dict(raises or {})
        FakeRunner.instances.append(self)

    def run(self, f):
        self.calls.append(f)
        base = gate.case_base(f)
        if base in self.raises:
            raise self.raises[base]
        if self.behavior is not None:
            self.behavior(self.paths, f)
        verdict = self.verdicts.get(base, gate.PASS)
        return {"用例": f, "判定": verdict, "备注": ""}, "OK  ", ""


def make_fake_runner_class(verdicts=None, behavior=None, raises=None):
    """返回一个可传给 gate.CaseRunner 的类; 实例可通过 FakeRunner.instances 取回。"""
    class _Runner(FakeRunner):
        def __init__(self, paths, strict=False, exact=False, sh_func=None):
            FakeRunner.__init__(self, verdicts, behavior, raises,
                                paths, strict, exact, sh_func)
    return _Runner


@contextlib.contextmanager
def patched_gate(root, td):
    with mock.patch.object(gate, "ROOT", root), \
            mock.patch.object(gate, "TD", td):
        yield


@contextlib.contextmanager
def captured_stdout():
    buf = io.StringIO()
    with contextlib.redirect_stdout(buf):
        yield buf


class GateTestBase(unittest.TestCase):
    """临时假仓库 + 假编译器 + 假 CaseRunner。"""

    def setUp(self):
        FakeRunner.instances = []
        self.root = tempfile.mkdtemp(prefix="native_integrity_")
        self.addCleanup(self._cleanup_root)
        self.td = os.path.join(self.root, "测试")
        os.makedirs(self.td)
        self.out = os.path.join(self.root, "_T2", "_out")
        write_file(os.path.join(self.root, "AT-V2.exe"), b"MZ")
        self.compiler = os.path.join(self.root, "AT-V2.exe")
        self._saved_state = None

    def _cleanup_root(self):
        # 测试里可能被模拟成"删不掉"的路径; 强制去只读后清理
        for base, dirs, files in os.walk(self.root):
            for name in files:
                try:
                    os.chmod(os.path.join(base, name), stat.S_IWRITE)
                except OSError:
                    pass
        shutil.rmtree(self.root, ignore_errors=True)

    def add_case(self, name, expected=(), body=""):
        lines = ["// 期望: " + e for e in expected]
        lines.append(body or "类 T { 公开: 声明 运行(){ 返回值 0; }; };")
        write_file(os.path.join(self.td, name + ".at"),
                   "\n".join(lines) + "\n", newline="\n")
        return name + ".at"

    def add_user_package_state(self):
        """模拟工作区里已有的用户包目录 / 索引(内容必须原样归还)。"""
        self.pkg_dir = os.path.join(self.root, "_69atp_tmp")
        write_file(os.path.join(self.pkg_dir, "a.txt"), "用户原内容")
        self.index = os.path.join(self.root, "测试", "包", "索引.at")
        write_file(self.index, "用户索引\n")
        self.lock = os.path.join(self.root, "包.lock")
        write_file(self.lock, "用户锁\n")

    def run_main(self, args, runner_cls):
        with patched_gate(self.root, self.td), \
                mock.patch.object(gate, "CaseRunner", runner_cls), \
                captured_stdout() as buf:
            code = gate.main(["--cc", self.compiler, "--out", self.out] + list(args))
        return code, buf.getvalue()

    def run_dirs(self):
        if not os.path.isdir(self.out):
            return []
        return sorted(os.path.join(self.out, n) for n in os.listdir(self.out)
                      if os.path.isdir(os.path.join(self.out, n)))


class RepoTempSelectionTests(unittest.TestCase):
    def test_non_package_cases_need_no_isolation(self):
        self.assertEqual(gate.repo_temp_paths_for(
            ["01_变量声明.at", "55_异常处理.at", "66_中文符号.at"]), [])

    def test_readonly_package_cases_need_no_isolation(self):
        # 只读引用.包导入 / 负向编译期失败 -> 不写运行期临时目录
        for f in ("68_包管理.at", "68_包管理_缺包.at",
                  "72_嵌套包.at", "72_包导入_版本范围.at",
                  "72_包导入_版本范围不符.at", "70_依赖解析_版本不符.at"):
            self.assertEqual(gate.repo_temp_paths_for([f]), [], f)

    def test_writer_cases_map_to_expected_paths(self):
        got = gate.repo_temp_paths_for(["69_atp工具.at"])
        self.assertEqual(got, ["_69atp_tmp", "测试/包/索引.at"])
        got = gate.repo_temp_paths_for(["70_依赖解析.at", "71_包工具扩展.at"])
        self.assertEqual(got, ["_70atp_tmp", "测试/包/索引.at",
                               "_71atp_tmp"])
        self.assertEqual(gate.repo_temp_paths_for(["73_zip与发布.at"]),
                         ["_73atp_tmp"])

    def test_unknown_or_manual_case_is_not_guessed(self):
        self.assertEqual(gate.repo_temp_paths_for(["999_未来包用例.at"]), [])
        self.assertEqual(gate.repo_temp_paths_for(["_pkgmin.at"]), [])

    def test_write_mapping_covers_all_repo_package_cases(self):
        """检查包管理用例写入的路径是否已登记。"""
        td = os.path.join(REPO, "测试")
        if not os.path.isdir(td):
            self.skipTest("没有 测试 目录")
        write_hint = re.compile(
            r"创建文件夹|二进制写入|atp安装|atp写锁|atp升级|atp卸载|"
            r"atp重装|atp创建|atp远程|包\.lock")
        missing = []
        for f in sorted(os.listdir(td)):
            if not f.endswith(".at"):
                continue
            base = gate.case_base(f)
            if not gate.SERIAL_CASES.match(f):
                continue
            if f.startswith("_") or base in gate.NEGATIVE or base in gate.FROZEN:
                continue
            text = read_file(os.path.join(td, f))
            if write_hint.search(text) and base not in gate.REPO_TEMP_WRITES:
                missing.append(f)
        self.assertEqual(missing, [],
                         "这些包用例会写仓库临时文件但没登记隔离路径: %r" % missing)
        for base, rels in gate.REPO_TEMP_WRITES.items():
            self.assertTrue(os.path.isfile(os.path.join(td, base + ".at")),
                            "映射里的用例不存在: %s" % base)
            for rel in rels:
                self.assertIn(rel, gate.ATP_TMP_GLOBS,
                              "映射路径不在 ATP_TMP_GLOBS: %s" % rel)


class ExitCodeTruthTests(GateTestBase):
    def test_no_matching_filter_is_config_error_2(self):
        self.add_case("01_变量声明", ["ok"])
        cls = make_fake_runner_class()
        code, out = self.run_main(["绝对不存在的用例xyz"], cls)
        self.assertEqual(code, 2, out)
        self.assertIn("选择错误", out)
        # 选择错误在创建 run 目录之前返回
        self.assertEqual(self.run_dirs(), [])

    def test_list_ignores_filters_and_needs_no_compiler(self):
        self.add_case("01_变量声明", ["ok"])
        os.remove(self.compiler)
        cls = make_fake_runner_class()
        code, out = self.run_main(["--list", "不存在的片段"], cls)
        self.assertEqual(code, 0, out)
        self.assertIn("用例分类(共 1 个)", out)
        self.assertIn("01_变量声明.at", out)
        self.assertEqual(FakeRunner.instances, [])

    def test_explicit_non_scoring_case_is_not_a_failure(self):
        self.add_case("_demo_x", ["ok"])
        cls = make_fake_runner_class({"_demo_x": "运行崩溃(0xC0000139)"})
        code, out = self.run_main(["_demo_x"], cls)
        self.assertEqual(code, 0, out)
        self.assertIn("只选了不计分用例", out)
        # 退出码与报告一致。
        run_dirs = self.run_dirs()
        self.assertEqual(len(run_dirs), 1)
        summary = read_file(os.path.join(run_dirs[0], "_汇总.md"))
        self.assertIn("| 门禁退出码 | 0 |", summary)

    def test_explicit_interactive_case_is_not_a_failure(self):
        self.add_case("15_模块导入", ["ok"])
        cls = make_fake_runner_class({"15_模块导入": gate.NEED_MANUAL})
        code, out = self.run_main(["15_模块导入"], cls)
        self.assertEqual(code, 0, out)

    def test_full_run_without_gate_cases_still_fails_1(self):
        self.add_case("_demo_x", ["ok"])
        self.add_case("15_模块导入", ["ok"])
        cls = make_fake_runner_class({"15_模块导入": gate.NEED_MANUAL})
        code, out = self.run_main([], cls)
        self.assertEqual(code, 1, out)
        self.assertIn("没有可计分的门禁用例", out)
        # 默认跳过手工夹具
        self.assertEqual(FakeRunner.instances[0].calls, ["15_模块导入.at"])

    def test_runner_exception_fails_gate_and_is_reported(self):
        self.add_case("01_变量声明", ["ok"])
        cls = make_fake_runner_class(raises={"01_变量声明": RuntimeError("boom")})
        code, out = self.run_main(["01_变量声明"], cls)
        self.assertEqual(code, 1, out)
        run_dirs = self.run_dirs()
        self.assertEqual(len(run_dirs), 1)
        summary = read_file(os.path.join(run_dirs[0], "_汇总.md"))
        self.assertIn("门禁自身异常", summary)
        self.assertIn("boom", summary)

    def test_package_run_restores_user_state_and_removes_run_output(self):
        self.add_case("69_atp工具", ["ok"])
        self.add_user_package_state()
        seen = {}

        def behavior(paths, f):
            seen["pkg_gone"] = not os.path.exists(self.pkg_dir)
            seen["index_gone"] = not os.path.exists(self.index)
            # 模拟用例运行期写入
            write_file(os.path.join(self.pkg_dir, "本次新建.txt"), "run")
            write_file(self.index, "本次索引\n")

        cls = make_fake_runner_class(behavior=behavior)
        code, out = self.run_main(["69_atp工具"], cls)
        self.assertEqual(code, 0, out)
        self.assertTrue(seen.get("pkg_gone"), "包管理运行期间用户目录应先被隔离")
        self.assertTrue(seen.get("index_gone"), "包管理运行期间索引应先被隔离")
        # 清理生成文件并还原原件。
        self.assertEqual(read_file(os.path.join(self.pkg_dir, "a.txt")),
                         "用户原内容")
        self.assertFalse(os.path.exists(
            os.path.join(self.pkg_dir, "本次新建.txt")))
        self.assertEqual(read_file(self.index), "用户索引\n")
        self.assertEqual(read_file(self.lock), "用户锁\n")
        # 隔离目录里不应再有原件残留
        run_dir = self.run_dirs()[0]
        self.assertFalse(os.path.exists(os.path.join(
            run_dir, "_quarantine", "_69atp_tmp", "a.txt")))
        summary = read_file(os.path.join(run_dir, "_汇总.md"))
        self.assertIn("仓库临时隔离: _69atp_tmp, 测试/包/索引.at", summary)
        self.assertIn("隔离归还: 2/2", summary)

    def test_non_package_run_never_moves_user_files(self):
        self.add_case("01_变量声明", ["ok"])
        self.add_user_package_state()
        seen = {}

        def behavior(paths, f):
            seen["pkg_exists"] = os.path.exists(self.pkg_dir)
            seen["pkg_text"] = read_file(os.path.join(self.pkg_dir, "a.txt"))
            seen["index"] = read_file(self.index)
            seen["quarantine"] = os.path.exists(os.path.join(paths.out, "_quarantine"))

        cls = make_fake_runner_class(behavior=behavior)
        code, out = self.run_main(["01_变量声明"], cls)
        self.assertEqual(code, 0, out)
        self.assertTrue(seen.get("pkg_exists"), "非包管理运行不应移动用户包目录")
        self.assertEqual(seen.get("pkg_text"), "用户原内容")
        self.assertEqual(seen.get("index"), "用户索引\n")
        self.assertFalse(seen.get("quarantine"))
        self.assertFalse(os.path.exists(os.path.join(
            self.run_dirs()[0], "_quarantine")))

    def test_no_clean_package_run_warns_and_does_not_move(self):
        self.add_case("69_atp工具", ["ok"])
        self.add_user_package_state()
        cls = make_fake_runner_class()
        code, out = self.run_main(["--no-clean", "69_atp工具"], cls)
        self.assertEqual(code, 0, out)
        self.assertIn("--no-clean", out)
        self.assertIn("可能污染", out)
        self.assertEqual(read_file(os.path.join(self.pkg_dir, "a.txt")),
                         "用户原内容")
        self.assertEqual(read_file(self.index), "用户索引\n")
        self.assertFalse(os.path.exists(os.path.join(
            self.run_dirs()[0], "_quarantine")))


# 2. 隔离/归还的失败路径(不丢原件)

class QuarantineSafetyTests(GateTestBase):
    def test_failed_quarantine_keeps_user_file_and_blocks_run(self):
        self.add_case("69_atp工具", ["ok"])
        self.add_user_package_state()
        cls = make_fake_runner_class()
        real_move = shutil.move
        user_pkg = os.path.normcase(os.path.abspath(self.pkg_dir))

        def flaky_move(src, dst, *a, **k):
            if os.path.normcase(os.path.abspath(str(src))) == user_pkg:
                raise PermissionError("simulated lock")
            return real_move(src, dst, *a, **k)

        with patched_gate(self.root, self.td), \
                mock.patch.object(gate, "CaseRunner", cls), \
                mock.patch.object(gate.shutil, "move", flaky_move), \
                captured_stdout() as buf:
            code = gate.main(["--cc", self.compiler, "--out", self.out,
                              "69_atp工具"])
        out = buf.getvalue()
        self.assertEqual(code, 2, out)
        self.assertIn("无法安全隔离", out)
        # 用户原件没被删, 也没被跑用例覆盖; 串行用例被拒绝执行
        self.assertEqual(read_file(os.path.join(self.pkg_dir, "a.txt")),
                         "用户原内容")
        self.assertEqual(FakeRunner.instances[0].calls, [])
        # 索引本来可以正常隔离/归还
        self.assertEqual(read_file(self.index), "用户索引\n")

    def test_undeletable_run_output_is_moved_aside_then_restored(self):
        self.add_case("69_atp工具", ["ok"])
        self.add_user_package_state()
        cls = make_fake_runner_class()

        def behavior(paths, f):
            write_file(os.path.join(self.pkg_dir, "本次新建.txt"), "run")

        cls = make_fake_runner_class(behavior=behavior)
        real_safe_remove = gate.safe_remove
        pkg = os.path.normcase(os.path.abspath(self.pkg_dir))

        def flaky_safe_remove(path, allowed_root):
            if os.path.normcase(os.path.abspath(str(path))) == pkg:
                raise gate.GateConfigError("simulated undeletable")
            return real_safe_remove(path, allowed_root)

        with patched_gate(self.root, self.td), \
                mock.patch.object(gate, "CaseRunner", cls), \
                mock.patch.object(gate, "safe_remove", flaky_safe_remove), \
                captured_stdout() as buf:
            code = gate.main(["--cc", self.compiler, "--out", self.out,
                              "69_atp工具"])
        out = buf.getvalue()
        self.assertEqual(code, 0, out)
        # 未清理的产物移入 _leftover，原件按清单还原。
        self.assertEqual(read_file(os.path.join(self.pkg_dir, "a.txt")),
                         "用户原内容")
        self.assertFalse(os.path.exists(
            os.path.join(self.pkg_dir, "本次新建.txt")))
        run_dir = self.run_dirs()[0]
        leftover = os.path.join(run_dir, "_leftover", "_69atp_tmp",
                                "本次新建.txt")
        self.assertTrue(os.path.isfile(leftover), "本次产物应在 _leftover 里")
        self.assertIn("_leftover", out)

    def test_restore_failure_is_exit_2_and_keeps_original_in_run_dir(self):
        self.add_case("69_atp工具", ["ok"])
        self.add_user_package_state()
        cls = make_fake_runner_class()

        def behavior(paths, f):
            write_file(os.path.join(self.pkg_dir, "本次新建.txt"), "run")

        cls = make_fake_runner_class(behavior=behavior)
        real_move = shutil.move
        user_pkg = os.path.normcase(os.path.abspath(self.pkg_dir))

        def flaky_move(src, dst, *a, **k):
            # 只拦"归还"方向(dst 是用户路径); 隔离方向(dst 在 run 目录)正常
            if os.path.normcase(os.path.abspath(str(dst))) == user_pkg:
                raise PermissionError("simulated restore lock")
            return real_move(src, dst, *a, **k)

        with patched_gate(self.root, self.td), \
                mock.patch.object(gate, "CaseRunner", cls), \
                mock.patch.object(gate.shutil, "move", flaky_move), \
                captured_stdout() as buf:
            code = gate.main(["--cc", self.compiler, "--out", self.out,
                              "69_atp工具"])
        out = buf.getvalue()
        self.assertEqual(code, 2, out)
        self.assertIn("隔离/归还未完成", out)
        # 原件没丢: 还在 run 目录的 _quarantine 里(用户可手工恢复)
        run_dir = self.run_dirs()[0]
        kept = os.path.join(run_dir, "_quarantine", "_69atp_tmp", "a.txt")
        self.assertTrue(os.path.isfile(kept))
        self.assertEqual(read_file(kept), "用户原内容")
        # 报告里的退出码也必须如实写 2
        summary = read_file(os.path.join(run_dir, "_汇总.md"))
        self.assertIn("| 门禁退出码 | 2 |", summary)

    def test_cleanup_metadata_records_failure_and_kept_path(self):
        root = tempfile.mkdtemp(prefix="native_integrity_cleanup_")
        self.addCleanup(shutil.rmtree, root, True)
        run_dir = os.path.join(root, "run")
        os.makedirs(run_dir)
        # 构造一个"原件已被移走、但 kept 不存在"的坏 manifest
        rel = "_69atp_tmp"
        state = {}
        restored = gate.cleanup_and_restore_repo_temp(
            [rel], root, run_dir, [{"rel": rel, "kind": "dir"}],
            protected=[], state=state)
        self.assertEqual(restored, 0)
        self.assertEqual(state["expected"], 1)
        self.assertTrue(state["restore_failed"])
        self.assertEqual(state["restore_failed"][0]["stage"], "restore")

    def test_cleanup_keeps_preexisting_unquarantined_path(self):
        """隔离中途异常(manifest 为空)时, 运行前已存在的原件不能被当产物删掉。"""
        root = tempfile.mkdtemp(prefix="native_integrity_preexist_")
        self.addCleanup(shutil.rmtree, root, True)
        pkg = os.path.join(root, "_69atp_tmp")
        write_file(os.path.join(pkg, "a.txt"), "用户原内容")
        run_dir = os.path.join(root, "run")
        os.makedirs(run_dir)
        state = {}
        restored = gate.cleanup_and_restore_repo_temp(
            ["_69atp_tmp"], root, run_dir, [],
            protected=[], pre_existing=["_69atp_tmp"], state=state)
        self.assertEqual(restored, 0)               # 没隔离就没有可归还的
        self.assertEqual(state["restore_failed"], [])
        self.assertEqual(read_file(os.path.join(pkg, "a.txt")), "用户原内容")


# 3. 预期失败 / 4. 子进程异常 / 5. 弱通过备注

class ReparsePointSafetyTests(GateTestBase):
    @staticmethod
    def _drop_link(path):
        try:
            if os.path.islink(path):
                os.unlink(path)
            elif os.path.isdir(path):
                os.rmdir(path)
        except OSError:
            pass

    def _make_link(self, src, dst):
        try:
            os.symlink(src, dst, target_is_directory=True)
            self.addCleanup(self._drop_link, dst)
            return True
        except (OSError, NotImplementedError):
            pass
        if os.name == "nt":
            p = subprocess.run(["cmd", "/c", "mklink", "/J", dst, src],
                               capture_output=True)
            if p.returncode == 0:
                self.addCleanup(self._drop_link, dst)
                return True
        return False

    def test_directory_containing_reparse_point_is_not_moved(self):
        self.add_user_package_state()
        target = os.path.join(self.root, "target_dir")
        os.makedirs(target)
        link = os.path.join(self.pkg_dir, "热更新点")
        if not self._make_link(target, link):
            self.skipTest("当前环境不能创建 junction/symlink")
        run_dir = os.path.join(self.root, "run")
        os.makedirs(run_dir)
        state = {}
        manifest = gate.quarantine_repo_temp(["_69atp_tmp"], self.root, run_dir,
                                             state=state)
        self.assertEqual(manifest, [])
        self.assertIn("_69atp_tmp", state["protected"])
        self.assertTrue(os.path.isdir(self.pkg_dir))
        self.assertTrue(os.path.exists(link))
        self.assertEqual(read_file(os.path.join(self.pkg_dir, "a.txt")),
                         "用户原内容")

    def test_package_run_refuses_when_reparse_point_blocks_isolation(self):
        self.add_case("69_atp工具", ["ok"])
        self.add_user_package_state()
        target = os.path.join(self.root, "target_dir")
        os.makedirs(target)
        link = os.path.join(self.pkg_dir, "热更新点")
        if not self._make_link(target, link):
            self.skipTest("当前环境不能创建 junction/symlink")
        cls = make_fake_runner_class()
        code, out = self.run_main(["69_atp工具"], cls)
        self.assertEqual(code, 2, out)
        self.assertIn("无法安全隔离", out)
        self.assertEqual(FakeRunner.instances[0].calls, [])
        self.assertEqual(read_file(os.path.join(self.pkg_dir, "a.txt")),
                         "用户原内容")


class CaseRunnerTruthTests(GateTestBase):
    def _paths(self):
        log = os.path.join(self.out, "_日志")
        os.makedirs(log, exist_ok=True)
        return gate.GatePaths(root=self.root, td=self.td,
                              compiler=self.compiler, out=self.out, log=log)

    def _run_with_responses(self, name, responses, strict=False, exact=False):
        class FakeSH:
            def __init__(self):
                self.calls = []

            def __call__(self, cmd, cwd, timeout, out_path, err_path,
                         stdin_path=None):
                self.calls.append(list(cmd))
                rc, stdout_text, stderr_text = responses.pop(0)
                write_file(out_path, (stdout_text or "").encode("utf-8"))
                write_file(err_path, (stderr_text or "").encode("utf-8"))
                for arg in cmd:
                    if isinstance(arg, str) and arg.startswith("-out="):
                        write_file(arg[len("-out="):], b"product")
                return rc, 0.0

        fake = FakeSH()
        runner = gate.CaseRunner(self._paths(), strict=strict, exact=exact,
                                 sh_func=fake)
        row, mark, msg = runner.run(name)
        return row, mark, msg, fake

    def test_negative_keyword_matches_without_misc_fish_prefix(self):
        self.add_case("68_包管理_缺包")
        row, mark, _, fake = self._run_with_responses(
            "68_包管理_缺包.at", [(1, "", "致命错误: 包不存在")])
        self.assertEqual(row["判定"], gate.NEG_PASS)
        self.assertEqual(mark, "--")
        self.assertEqual(len(fake.calls), 1)   # 编译失败即停, 不继续流水线
        self.assertIn("包不存在", row["备注"])

    def test_retry_still_timeout_note_is_truthful(self):
        self.add_case("90_慢用例", ["hello"])
        row, _, _, fake = self._run_with_responses("90_慢用例.at", [
            (0, "asm", ""), (0, "", ""), (0, "", ""),
            (gate.TIMEOUT_CODE, "", ""),
            (gate.TIMEOUT_CODE, "", ""),
        ])
        self.assertEqual(row["判定"], "运行超时(>30s)")
        self.assertEqual(row.get("重试"), 1)
        self.assertIn("重试后仍超时", row["备注"])
        self.assertEqual(len(fake.calls), 5)

    def test_step_failure_uses_real_step_timeout(self):
        self.assertIn("链接超时(>42s)",
                      gate.step_failure("链接", gate.TIMEOUT_CODE, 0,
                                        timeout=42))
        self.assertIn("链接超时(>600s)",
                      gate.step_failure("链接", gate.TIMEOUT_CODE, 0))

    def test_diag_falls_back_to_last_nonempty_lines(self):
        path = os.path.join(self.root, "diag.txt")
        write_file(path, "alpha\n\nbeta\ngamma\n")
        self.assertEqual(gate.diag(path), "beta | gamma")

    def test_sh_kills_child_on_keyboard_interrupt(self):
        out = os.path.join(self.root, "o.bin")
        err = os.path.join(self.root, "e.bin")
        killed = []

        class FakePopen:
            pid = 4242

            def __init__(self, *a, **k):
                self.returncode = None
                self.killed = False

            def wait(self, timeout=None):
                raise KeyboardInterrupt()

            def kill(self):
                self.killed = True

        fake = FakePopen()
        with mock.patch.object(gate.subprocess, "Popen",
                               lambda *a, **k: fake), \
                mock.patch.object(gate, "_kill_tree", killed.append):
            with self.assertRaises(KeyboardInterrupt):
                gate.sh(["x"], self.root, 1, out, err)
        self.assertEqual(killed, [4242])
        self.assertTrue(fake.killed)

    def test_self_check_contract_replaces_weak_pass(self):
        self.add_case("63_并发")
        stdout = ("OK1 异步计算: 80\nOK2 双任务: 101/202\n"
                  "OK3 全局共享: 1\nOK4 任务对象: <任务>\n"
                  "OK5 等待后结果: 7\n")
        row, mark, _, _ = self._run_with_responses("63_并发.at", [
            (0, "asm", ""), (0, "", ""), (0, "", ""), (0, stdout, "")])
        self.assertEqual(row["判定"], gate.PASS)
        self.assertNotEqual(row["判定"], gate.PASS_EXIT_ONLY)
        self.assertIn("自校验契约", row["备注"])
        self.assertEqual(row["期望"], 5)          # 契约断言数写进报告
        self.assertEqual(mark, "OK  ")

    def test_self_check_contract_fails_on_fail_marker(self):
        self.add_case("64_通道")
        stdout = ("OK1 通道收发: 42\nOK2 FIFO顺序: 1/2/3\n"
                  "OK3 生产者消费者: 100\nFAIL4: 通道对象\n")
        row, mark, _, _ = self._run_with_responses("64_通道.at", [
            (0, "asm", ""), (0, "", ""), (0, "", ""), (0, stdout, "")])
        self.assertNotIn(row["判定"], gate.PASS_VERDICTS)
        self.assertIn("FAIL", row["判定"] + row["备注"])
        self.assertEqual(mark, "!!  ")

    def test_66_contract_asserts_explicit_lines(self):
        self.add_case("66_中文符号")
        expected = "\n".join(gate.SELF_CHECK["66_中文符号"]["lines"]) + "\n"
        row, _, _, _ = self._run_with_responses("66_中文符号.at", [
            (0, "asm", ""), (0, "", ""), (0, "", ""), (0, expected, "")],
            exact=True)
        self.assertEqual(row["判定"], gate.PASS)
        # 源码里明确要求的一行缺失 -> 失败(不再只看退出码)
        row, mark, _, _ = self._run_with_responses("66_中文符号.at", [
            (0, "asm", ""), (0, "", ""), (0, "", ""),
            (0, expected.replace("S13: 18\n", ""), "")])
        self.assertNotIn(row["判定"], gate.PASS_VERDICTS)
        self.assertIn("缺", row["判定"] + row["备注"])
        self.assertEqual(mark, "!!  ")

    def test_contract_does_not_apply_to_similar_name(self):
        self.add_case("63_并发_副本")
        row, _, _, _ = self._run_with_responses("63_并发_副本.at", [
            (0, "asm", ""), (0, "", ""), (0, "", ""), (0, "随便\n", "")])
        self.assertEqual(row["判定"], gate.PASS_EXIT_ONLY)


# 5b. 自校验契约(SELF_CHECK): 按确切用例名的显式断言

SELF_CHECK_OK_CASES = (
    "55_逻辑运算符中文", "57_字符串插值", "58_结果类型", "59_模式匹配",
    "60_运算符重载", "61_泛型", "62_联合类型", "63_并发", "64_通道",
)
SELF_CHECK_LINE_CASES = ("66_中文符号",)
SELF_CHECK_CASES = SELF_CHECK_OK_CASES + SELF_CHECK_LINE_CASES

SOURCE_OK_MARKER_RX = re.compile(r"OK(\d+)(?!\d)")
# 66 源码里逐行打印的 S* 标签(兼容半角/全角括号与引号)
SOURCE_S_TAG_RX = re.compile(r"打印\s*[（(]\s*[\"“]\s*(S\d+b?):")


class SelfCheckContractTests(unittest.TestCase):
    """契约完整性: 断言必须来自源码里明确的预期, 不是旧输出/结果倒推。"""

    def test_contract_is_keyed_by_exact_case_name(self):
        for base in SELF_CHECK_CASES:
            self.assertIs(gate.self_check_for(base), gate.SELF_CHECK[base])
            self.assertIsNone(gate.self_check_for(base + "_副本"))
            self.assertIsNone(gate.self_check_for(base.split("_")[0]))
        self.assertIsNone(gate.self_check_for("99_不存在"))
        self.assertEqual(set(gate.SELF_CHECK), set(SELF_CHECK_CASES),
                         "契约表必须正好覆盖这 10 个用例")

    def test_contract_specs_are_well_formed(self):
        for base, spec in gate.SELF_CHECK.items():
            ok = tuple(spec.get("ok") or ())
            lines = tuple(spec.get("lines") or ())
            self.assertTrue(ok or lines, "%s: 空契约会被当假绿" % base)
            self.assertFalse(ok and lines, "%s: 同时给 ok/lines 语义不清" % base)
            self.assertEqual(len(ok), len(set(ok)), base)
            self.assertEqual(len(lines), len(set(lines)), base)
            self.assertIn("FAIL", spec.get("forbidden") or (),
                          "%s: 必须禁止自校验 FAIL 标记" % base)

    def test_ok_contract_matches_source_prints(self):
        td = os.path.join(REPO, "测试")
        if not os.path.isdir(td):
            self.skipTest("没有 测试 目录")
        for base in SELF_CHECK_OK_CASES:
            path = os.path.join(td, base + ".at")
            if not os.path.isfile(path):
                self.skipTest("缺少真实用例: %s" % path)
            printed = []
            for m in SOURCE_OK_MARKER_RX.finditer(read_file(path)):
                if m.group(0) not in printed:
                    printed.append(m.group(0))
            self.assertEqual(tuple(printed), tuple(gate.SELF_CHECK[base]["ok"]),
                             "%s: 契约 OK 标识与源码自校验打印不一致" % base)

    def test_66_contract_matches_source_explicit_values(self):
        path = os.path.join(REPO, "测试", "66_中文符号.at")
        if not os.path.isfile(path):
            self.skipTest("缺少真实用例: %s" % path)
        text = read_file(path)
        lines = gate.SELF_CHECK["66_中文符号"]["lines"]
        tags = SOURCE_S_TAG_RX.findall(text)
        self.assertEqual(len(tags), 17, "66 源码 S* 打印条数变了: %r" % (tags,))
        self.assertEqual([ln.split(":")[0] for ln in lines], tags)
        comments = re.findall(r"//\s*期望\s+(S\d+b?):\s*(\S+)", text)
        self.assertTrue(comments, "66 源码里应有 `// 期望 S*: 值` 注释")
        for tag, value in comments:
            self.assertIn("%s: %s" % (tag, value), lines,
                          "66 源码注释期望未写进契约: %s: %s" % (tag, value))
        literal = re.compile(r"打印\s*[（(]\s*\"([^\"]+)\"\s*[）)]")
        for body in literal.findall(text):
            if re.match(r"^S\d+b?:", body):
                self.assertIn(body, lines, "66 字面量打印未写进契约: %r" % body)


class SelfCheckJudgeTests(unittest.TestCase):
    """判定函数: 全部 OK 且无 FAIL; strict/exact 的附加约束; 空契约不假绿。"""

    SPEC = {"ok": ("OK1", "OK2"), "forbidden": ("FAIL",)}

    def test_all_markers_present_passes(self):
        j = gate.judge_self_check(self.SPEC, ["OK1 甲", "OK2 乙", "无关输出"])
        self.assertEqual(j.verdict, gate.PASS)      # partial 允许多余行
        self.assertIn("2 个 OK 标识", j.note)
        self.assertIn("无 FAIL", j.note)

    def test_ok1_is_not_satisfied_by_ok10(self):
        j = gate.judge_self_check(self.SPEC, ["OK10 假", "OK2 乙"])
        self.assertNotEqual(j.verdict, gate.PASS)
        self.assertIn("OK1", j.note)

    def test_fail_marker_fails_even_when_all_markers_present(self):
        j = gate.judge_self_check(self.SPEC, ["OK1 甲", "OK2 乙", "FAIL2 坏"])
        self.assertNotEqual(j.verdict, gate.PASS)
        self.assertIn("FAIL", j.verdict)
        self.assertIn("FAIL2 坏", j.note)

    def test_strict_requires_declared_order(self):
        self.assertEqual(
            gate.judge_self_check(self.SPEC, ["OK1 甲", "OK2 乙"],
                                  gate.MODE_STRICT).verdict, gate.PASS)
        j = gate.judge_self_check(self.SPEC, ["OK2 乙", "OK1 甲"],
                                  gate.MODE_STRICT)
        self.assertNotEqual(j.verdict, gate.PASS)
        self.assertIn("顺序", j.verdict)

    def test_exact_requires_one_line_per_marker(self):
        self.assertEqual(
            gate.judge_self_check(self.SPEC, ["OK1 甲", "OK2 乙"],
                                  gate.MODE_EXACT).verdict, gate.PASS)
        for actual in (["OK1 甲", "OK2 乙", "多出来的行"],
                       ["OK1 甲", "OK1 甲", "OK2 乙"],
                       ["OK2 乙", "OK1 甲"]):
            j = gate.judge_self_check(self.SPEC, actual, gate.MODE_EXACT)
            self.assertNotEqual(j.verdict, gate.PASS, actual)

    def test_66_lines_modes(self):
        spec = gate.SELF_CHECK["66_中文符号"]
        full = list(spec["lines"])
        for mode in (gate.MODE_PARTIAL, gate.MODE_STRICT, gate.MODE_EXACT):
            self.assertEqual(gate.judge_self_check(spec, full, mode).verdict,
                             gate.PASS, mode)
        missing = [ln for ln in full if ln != "S13: 18"]
        j = gate.judge_self_check(spec, missing)
        self.assertNotEqual(j.verdict, gate.PASS)
        self.assertIn("缺", j.verdict)
        j = gate.judge_self_check(spec, full + ["S16: 多出来的行"],
                                  gate.MODE_EXACT)
        self.assertNotEqual(j.verdict, gate.PASS)
        self.assertIn("多", j.verdict)
        # FAIL 行即使明确期望行齐全也必须失败
        j = gate.judge_self_check(spec, full + ["S9 FAIL"])
        self.assertNotEqual(j.verdict, gate.PASS)

    def test_empty_contract_fails_closed(self):
        j = gate.judge_self_check({"ok": (), "lines": ()}, [])
        self.assertNotEqual(j.verdict, gate.PASS)
        self.assertIn("空契约", j.verdict)

    def test_unknown_mode_raises(self):
        with self.assertRaises(ValueError):
            gate.judge_self_check(self.SPEC, [], "loose")

    def test_judge_case_output_combines_both_contracts(self):
        base = "42_联合契约"
        with mock.patch.dict(gate.SELF_CHECK, {base: self.SPEC}):
            got = ["OK1 甲", "OK2 乙", "期望行"]
            j = gate.judge_case_output(base, ["期望行"], got)
            self.assertEqual(j.verdict, gate.PASS)
            # `// 期望:` 不满足时, 自校验满足也要失败
            j = gate.judge_case_output(base, ["缺少的期望行"], got)
            self.assertNotEqual(j.verdict, gate.PASS)
            # 自校验不满足时, `// 期望:` 满足也要失败
            j = gate.judge_case_output(
                base, ["期望行"], ["OK1 甲", "OK2 乙", "FAIL"])
            self.assertNotEqual(j.verdict, gate.PASS)
        # 没有契约的用例保持原语义(无断言 = 弱通过)
        j = gate.judge_case_output("99_无契约", [], ["随便"])
        self.assertEqual(j.verdict, gate.PASS_EXIT_ONLY)


# 6. 真实环境(可选): 独立 staging 包管理 + 少数原生 --cc 小样本

REAL_CC_ENV = os.environ.get("ATL_TEST_REAL_CC", "").strip()


def _resolve_real_cc():
    if not REAL_CC_ENV:
        return None
    if REAL_CC_ENV.lower() in ("auto", "1", "yes"):
        cc = os.path.join(REPO, "AT-V2.exe")
    else:
        cc = REAL_CC_ENV
    cc = os.path.abspath(cc)
    return cc if os.path.isfile(cc) else None


@unittest.skipUnless(REAL_CC_ENV, "设置 ATL_TEST_REAL_CC=auto 才跑真实原生小样本")
class RealStagingTests(unittest.TestCase):
    """在临时目录中检查 AT-V2 的编译和资源复制。"""

    @classmethod
    def setUpClass(cls):
        cls.cc = _resolve_real_cc()
        if not cls.cc:
            raise unittest.SkipTest("AT-V2.exe 不存在")

    def setUp(self):
        self.stage = tempfile.mkdtemp(prefix="native_integrity_stage_")
        self.addCleanup(shutil.rmtree, self.stage, True)
        self.user_pkg = os.path.join(REPO, "_69atp_tmp")
        self.user_index = os.path.join(REPO, "测试", "包", "索引.at")
        self.before_pkg = tree_snapshot(self.user_pkg)
        self.before_index = tree_snapshot(os.path.dirname(self.user_index))

    def tearDown(self):
        self.assertEqual(tree_snapshot(self.user_pkg), self.before_pkg,
                         "staging 测试动了用户 _69atp_tmp")
        self.assertEqual(tree_snapshot(os.path.dirname(self.user_index)),
                         self.before_index, "staging 测试动了用户 测试/包/")

    def _run(self, cmd, cwd, timeout=120):
        p = subprocess.run(cmd, cwd=cwd, capture_output=True,
                           timeout=timeout,
                           env=dict(os.environ, PYTHONIOENCODING="utf-8"))
        return (p.returncode,
                p.stdout.decode("utf-8", "replace"),
                p.stderr.decode("utf-8", "replace"))

    def test_atp_package_management_in_isolated_staging(self):
        stage = self.stage
        atp_path = os.path.join(REPO, "工具", "atp", "atp.at").replace("\\", "/")
        repo_dir = os.path.join(stage, "repo").replace("\\", "/")
        write_file(os.path.join(stage, "repo", "演示包", "atp.json"),
                   "# demo\n包名: 演示包\n版本: 1.0.0\n入口: 入口.at\n")
        write_file(os.path.join(stage, "repo", "演示包", "入口.at"),
                   "声明 f(参数){ 返回值 0; };\n")
        src = write_file(os.path.join(stage, "probe.at"), "\n".join([
            '引用.模块导入("%s");' % atp_path,
            "类 T {",
            "公开:",
            "    声明 运行(){",
            '        设 清单 = 引用.atp安装("演示包", "%s", "包/", "");' % repo_dir,
            '        设 已装 = 字节读取("包/演示包/atp.json", 0, 1048576);',
            '        如果(已装 == 空){ 打印("已装=0"); }否则{ 打印("已装=" + 引用.atp清单取值(已装, "版本")); };',
            '        引用.atp写锁(清单);',
            '        设 锁 = 字节读取("包.lock", 0, 1048576);',
            '        打印("锁=" + 引用.atp文本含行(锁, "演示包@1.0.0"));',
            '        设 索引 = 字节读取("%s/索引.at", 0, 1048576);' % repo_dir,
            '        如果(索引 == 空){ 打印("索引=0"); }否则{ 打印("索引=" + 引用.atp文本含行(索引, "演示包")); };',
            '        引用.atp搜索("演示", "%s");' % repo_dir,
            '        引用.atp卸载("演示包");',
            '        设 l = 文件.遍历目录("包");',
            '        打印("卸载后=" + l.长度());',
            "        返回值 0;",
            "    };",
            "};",
        ]) + "\n", newline="\n")

        asm, obj, exe = (os.path.join(stage, n) for n in
                         ("probe.asm", "probe.obj", "probe.exe"))
        rc, out, err = self._run([self.cc, src], stage)
        self.assertEqual(rc, 0, err[-800:])
        write_file(asm, out)
        rc, _, err = self._run([self.cc, "-obj", asm, "-out=" + obj], stage)
        self.assertEqual(rc, 0, err[-800:])
        rc, _, err = self._run([self.cc, "-link", obj, "-out=" + exe], stage)
        self.assertEqual(rc, 0, err[-800:])
        rc, run_out, err = self._run([exe], stage)
        self.assertEqual(rc, 0, err[-800:])
        for marker in ("已装=1.0.0", "锁=1", "索引=1",
                       "命中: 演示包@1.0.0", "已卸载包: 演示包", "卸载后=0"):
            self.assertIn(marker, run_out)
        # 全部写入都在 staging 内
        self.assertTrue(os.path.isfile(os.path.join(stage, "repo", "索引.at")))
        self.assertTrue(os.path.isfile(os.path.join(stage, "包.lock")))

    def test_real_gate_small_sample_does_not_touch_user_state(self):
        out_root = os.path.join(self.stage, "gate_out")
        cmd = [sys.executable, os.path.join(REPO, "run_tests_native.py"),
               "--cc", self.cc, "--out", out_root, "--no-clean",
               "01_变量声明", "66_中文符号", "68_包管理_缺包"]
        rc, out, err = self._run(cmd, REPO, timeout=300)
        self.assertEqual(rc, 0, out[-1500:] + err[-800:])
        run_dirs = [os.path.join(out_root, n) for n in os.listdir(out_root)
                    if os.path.isdir(os.path.join(out_root, n))]
        self.assertEqual(len(run_dirs), 1)
        tsv = read_file(os.path.join(run_dirs[0], "_结果.tsv"))
        self.assertIn("PASS", tsv)
        self.assertNotIn("PASS(仅退出码)", tsv)
        self.assertIn("负向契约通过", tsv)
        self.assertIn("无需隔离", out)             # 选中的用例不写包管理临时路径


if __name__ == "__main__":
    unittest.main(verbosity=2)
