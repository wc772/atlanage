#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""ATCLI 引擎增量构建单元测试（临时目录隔离，不碰仓库）"""
import io
import os
import shutil
import sys
import tempfile
import unittest
from contextlib import redirect_stdout
from unittest import mock

_HERE = os.path.dirname(os.path.abspath(__file__))
_REPO = os.path.dirname(_HERE)
if _REPO not in sys.path:
    sys.path.insert(0, _REPO)

import atcli_engine as eng
import atcli_sandbox

_MISSING = object()


# 小工具
def _write(path, data):
    parent = os.path.dirname(path)
    if parent:
        os.makedirs(parent, exist_ok=True)
    if isinstance(data, bytes):
        with open(path, "wb") as f:
            f.write(data)
    else:
        with open(path, "w", encoding="utf-8", newline="") as f:
            f.write(data)


def _read(path):
    with open(path, "rb") as f:
        return f.read()


def _py(code):
    """用当前解释器执行一段 Python（cwd 由引擎指向临时 ROOT）"""
    return [sys.executable, "-c", code]


class _TempRootCase(unittest.TestCase):
    """把引擎的 ROOT 重定向到系统临时目录，测试结束恢复并清理。"""

    def setUp(self):
        self._old_root = eng.ROOT
        self.tmp = tempfile.mkdtemp(prefix="atcli-inc-test-")
        eng.ROOT = self.tmp
        self._env_saved = {}
        self.addCleanup(self._restore)

    def _restore(self):
        eng.ROOT = self._old_root
        for name, old in self._env_saved.items():
            if old is _MISSING:
                os.environ.pop(name, None)
            else:
                os.environ[name] = old
        shutil.rmtree(self.tmp, ignore_errors=True)

    # 环境变量
    def setenv(self, name, value):
        if name not in self._env_saved:
            self._env_saved[name] = os.environ.get(name, _MISSING)
        if value is _MISSING:
            os.environ.pop(name, None)
        else:
            os.environ[name] = value

    # 路径 / 构建
    def path(self, *rel):
        return os.path.join(self.tmp, *rel)

    def build(self, nodes, targets, ctx=None, jobs=1, force=False):
        g = eng.Graph(nodes)
        ctx = ctx if ctx is not None else eng.Ctx()
        out = io.StringIO()
        with redirect_stdout(out):
            ok, rep = g.build(targets, ctx, jobs=jobs, force=force)
        return ok, rep, ctx, out.getvalue()


# 1. 指纹应在上游产物落盘后现算（懒计算）
class TestLazyWaveFingerprint(_TempRootCase):
    def _nodes(self, always=False):
        """gen.bin 由 gen 生成；use.bin 是 gen.bin 的副本 —— 典型生成型输入。"""
        return [
            eng.Node(
                name="gen",
                inputs=["seed.bin"],
                outputs=["gen.bin"],
                always=always,
                cmd=lambda c: _py(
                    "import pathlib;"
                    "pathlib.Path('gen.bin').write_bytes("
                    "pathlib.Path('seed.bin').read_bytes())"),
            ),
            eng.Node(
                name="use",
                deps=["gen"],
                inputs=["gen.bin"],
                outputs=["use.bin"],
                cmd=lambda c: _py(
                    "import pathlib;"
                    "pathlib.Path('use.bin').write_bytes("
                    "pathlib.Path('gen.bin').read_bytes())"),
            ),
        ]

    def test_generated_input_is_fingerprinted_after_upstream_runs(self):
        """生成 gen.bin 后计算下游节点的输入摘要。"""
        _write(self.path("seed.bin"), b"fresh")
        observed = []
        tmp = self.tmp
        orig = eng.Node.fingerprint

        def spy(self, ctx):
            if self.name == "use":
                observed.append(os.path.exists(os.path.join(tmp, "gen.bin")))
            return orig(self, ctx)

        with mock.patch.object(eng.Node, "fingerprint", spy):
            ok, rep, ctx, _out = self.build(self._nodes(), ["use"])
        self.assertTrue(ok, rep)
        self.assertEqual(rep["executed"], ["gen", "use"])
        self.assertEqual(observed, [True], "use 的指纹被在 gen.bin 落盘前计算了")

        ctx.save_state()
        ctx2 = eng.Ctx()
        ok2, rep2, _, _ = self.build(self._nodes(), ["use"], ctx=ctx2)
        self.assertTrue(ok2, rep2)
        self.assertEqual(rep2["executed"], [], "生成输入已落盘后，第二轮不应再重建")
        self.assertEqual(sorted(rep2["skipped"]), ["gen", "use"])
        self.assertEqual(_read(self.path("use.bin")), b"fresh")

    def test_always_upstream_output_change_invalidates_downstream(self):
        """上游每次都执行且写出了不同内容 ⇒ 下游不能拿旧快照命中缓存。

        第一轮先摆好上一轮的 gen.bin（v1），让旧实现能记录到一个"看起来正确"
        的指纹；第二轮 gen 重新写出 v2，旧实现仍用开跑前的 v1 计算 use 指纹，
        会把 use 误判为命中。新实现必须看到 v2 并重建 use。
        """
        _write(self.path("source.txt"), b"v1")
        _write(self.path("gen.bin"), b"v1")

        nodes = [
            eng.Node(
                name="gen",
                outputs=["gen.bin"],
                always=True,                    # 无条件执行（但指纹不包含 source.txt）
                cmd=lambda c: _py(
                    "import pathlib;"
                    "pathlib.Path('gen.bin').write_bytes("
                    "pathlib.Path('source.txt').read_bytes())"),
            ),
            eng.Node(
                name="use",
                deps=["gen"],
                inputs=["gen.bin"],
                outputs=["use.bin"],
                cmd=lambda c: _py(
                    "import pathlib;"
                    "pathlib.Path('use.bin').write_bytes("
                    "pathlib.Path('gen.bin').read_bytes())"),
            ),
        ]
        ok, rep, ctx, _ = self.build(nodes, ["use"])
        self.assertTrue(ok, rep)
        ctx.save_state()
        self.assertEqual(_read(self.path("use.bin")), b"v1")

        _write(self.path("source.txt"), b"v2")
        ctx2 = eng.Ctx()
        ok2, rep2, _, _ = self.build(nodes, ["use"], ctx=ctx2)
        self.assertTrue(ok2, rep2)
        self.assertIn("use", rep2["executed"], "上游重写生成输入后，下游必须重建")
        self.assertEqual(_read(self.path("gen.bin")), b"v2")
        self.assertEqual(_read(self.path("use.bin")), b"v2")


# 2. cached_ok 必须回验已记录的产物哈希
class TestCachedOkOutputHashes(_TempRootCase):
    def _primed_ctx(self, content=b"AAAA"):
        _write(self.path("artifact.bin"), content)
        node = eng.Node(name="art", outputs=["artifact.bin"], size_min=4)
        ctx = eng.Ctx()
        ctx.known[node.name] = "fp-1"
        ctx.state["nodes"][node.name] = {
            "fp": "fp-1",
            "outputs": {
                "artifact.bin": eng.file_fingerprint(self.path("artifact.bin")),
            },
        }
        return node, ctx

    def test_same_size_tamper_is_cache_miss(self):
        node, ctx = self._primed_ctx(b"AAAA")
        ok, why = ctx.cached_ok(node)
        self.assertTrue(ok, why)

        _write(self.path("artifact.bin"), b"BBBB")   # 尺寸相同，内容不同
        ok, why = ctx.cached_ok(node)
        self.assertFalse(ok)
        self.assertIn("内容变化", why)

    def test_missing_recorded_hash_is_cache_miss(self):
        """产物存在且尺寸达标，但旧缓存没有哈希记录 ⇒ 不能宣称命中。"""
        _write(self.path("artifact.bin"), b"AAAA")
        node = eng.Node(name="art", outputs=["artifact.bin"], size_min=4)
        ctx = eng.Ctx()
        ctx.known[node.name] = "fp-1"
        ctx.state["nodes"][node.name] = {"fp": "fp-1", "outputs": {}}
        ok, why = ctx.cached_ok(node)
        self.assertFalse(ok)
        self.assertIn("哈希", why)
        self.assertTrue(os.path.exists(self.path("artifact.bin")))

    def test_legacy_record_without_outputs_key_is_cache_miss(self):
        _write(self.path("artifact.bin"), b"AAAA")
        node = eng.Node(name="art", outputs=["artifact.bin"])
        ctx = eng.Ctx()
        ctx.known[node.name] = "fp-1"
        ctx.state["nodes"][node.name] = {"fp": "fp-1"}   # 旧格式
        ok, why = ctx.cached_ok(node)
        self.assertFalse(ok)
        self.assertIn("哈希", why)

    def test_build_records_hash_and_rebuilds_tampered_output(self):
        def nodes():
            return [eng.Node(
                name="art",
                outputs=["artifact.bin"],
                size_min=4,
                cmd=lambda c: _py(
                    "import pathlib;"
                    "pathlib.Path('artifact.bin').write_bytes(b'good')"),
            )]

        ok, rep, ctx, _ = self.build(nodes(), ["art"])
        self.assertTrue(ok, rep)
        self.assertEqual(rep["executed"], ["art"])
        rec = ctx.state["nodes"]["art"]
        self.assertEqual(
            rec["outputs"]["artifact.bin"],
            eng.file_fingerprint(self.path("artifact.bin")),
        )

        ctx.save_state()
        _write(self.path("artifact.bin"), b"evil")   # 与 good 同为 4 字节
        ctx2 = eng.Ctx()
        ok2, rep2, _, _ = self.build(nodes(), ["art"], ctx=ctx2)
        self.assertTrue(ok2, rep2)
        self.assertEqual(rep2["executed"], ["art"], "被篡改的同尺寸产物必须触发重建")
        self.assertEqual(_read(self.path("artifact.bin")), b"good")


# 3. Node.env_inputs
class TestEnvInputs(_TempRootCase):
    A = "ATCLI_INC_ENV_A"
    B = "ATCLI_INC_ENV_B"

    def fp(self, node):
        return node.fingerprint(eng.Ctx())

    def test_unset_empty_value_are_distinct(self):
        node = eng.Node(name="env", env_inputs=(self.A,))
        self.setenv(self.A, _MISSING)
        fp_unset = self.fp(node)
        self.setenv(self.A, "")
        fp_empty = self.fp(node)
        self.setenv(self.A, "x")
        fp_x = self.fp(node)
        self.setenv(self.A, "y")
        fp_y = self.fp(node)
        self.assertEqual(
            len({fp_unset, fp_empty, fp_x, fp_y}), 4,
            "未设置 / 空串 / 两个不同非空值必须是 4 个不同指纹",
        )

    def test_declaration_order_and_duplicates_do_not_matter(self):
        self.setenv(self.A, "1")
        self.setenv(self.B, "2")
        ab = eng.Node(name="same", env_inputs=(self.A, self.B))
        ba = eng.Node(name="same", env_inputs=(self.B, self.A))
        aa = eng.Node(name="same", env_inputs=(self.A, self.A))
        a = eng.Node(name="same", env_inputs=(self.A,))
        self.assertEqual(self.fp(ab), self.fp(ba))
        self.assertEqual(self.fp(aa), self.fp(a))

    def test_undeclared_env_is_ignored(self):
        plain = eng.Node(name="plain")
        self.setenv(self.A, "1")
        fp1 = self.fp(plain)
        self.setenv(self.A, "2")
        fp2 = self.fp(plain)
        self.assertEqual(fp1, fp2, "未声明 env_inputs 的节点不应受环境变量影响")

        declared = eng.Node(name="plain", env_inputs=(self.A,))
        self.assertNotEqual(self.fp(plain), self.fp(declared),
                            "声明后环境变量必须参与指纹（即使当前未设置）")

    def test_only_declared_variables_matter(self):
        node = eng.Node(name="env", env_inputs=(self.A,))
        self.setenv(self.A, "a")
        self.setenv(self.B, "b1")
        fp1 = self.fp(node)
        self.setenv(self.B, "b2")
        fp2 = self.fp(node)
        self.assertEqual(fp1, fp2)

    def test_declared_env_change_triggers_rebuild(self):
        code = ("import os, pathlib; "
                "pathlib.Path('env.txt').write_text(os.environ['%s'])" % self.A)

        def nodes():
            return [eng.Node(
                name="env",
                env_inputs=(self.A,),
                outputs=["env.txt"],
                cmd=lambda c: _py(code),
            )]

        self.setenv(self.A, "one")
        ok, rep, ctx, _ = self.build(nodes(), ["env"])
        self.assertTrue(ok, rep)
        ctx.save_state()
        self.assertEqual(_read(self.path("env.txt")).decode("utf-8"), "one")

        self.setenv(self.A, "two")
        ctx2 = eng.Ctx()
        ok2, rep2, _, _ = self.build(nodes(), ["env"], ctx=ctx2)
        self.assertTrue(ok2, rep2)
        self.assertEqual(rep2["executed"], ["env"], "声明的环境变量变化必须触发重建")
        self.assertEqual(_read(self.path("env.txt")).decode("utf-8"), "two")

    def test_undeclared_env_change_keeps_cache_hit(self):
        code = ("import os, pathlib; "
                "pathlib.Path('plain.txt').write_text(os.environ['%s'])" % self.A)

        def nodes():
            return [eng.Node(
                name="env_plain",
                outputs=["plain.txt"],
                cmd=lambda c: _py(code),
            )]

        self.setenv(self.A, "one")
        ok, rep, ctx, _ = self.build(nodes(), ["env_plain"])
        self.assertTrue(ok, rep)
        ctx.save_state()

        self.setenv(self.A, "two")
        ctx2 = eng.Ctx()
        ok2, rep2, _, _ = self.build(nodes(), ["env_plain"], ctx=ctx2)
        self.assertTrue(ok2, rep2)
        self.assertEqual(rep2["executed"], [])
        self.assertEqual(sorted(rep2["skipped"]), ["env_plain"])
        self.assertEqual(_read(self.path("plain.txt")).decode("utf-8"), "one")


class TestDryRunReadOnly(_TempRootCase):
    def test_dry_run_skips_sandbox_collect_verify_and_record(self):
        verify_calls = []
        record_calls = []

        def verify(ctx):
            verify_calls.append(1)
            return True, "dry-run 不应执行校验"

        def forbidden_record(self, node):
            record_calls.append(node.name)
            raise AssertionError("dry-run 不应写缓存记录")

        nodes = [
            eng.Node(
                name="plain",
                outputs=["plain.out"],
                verify=verify,
                cmd=lambda c: _py(
                    "import pathlib; pathlib.Path('plain.out').write_bytes(b'P')"),
            ),
            eng.Node(
                name="sb",
                outputs=["sb.out"],
                sandbox=True,
                verify=verify,
                cmd=lambda c: _py(
                    "import pathlib; pathlib.Path('sb.out').write_bytes(b'S')"),
            ),
            eng.Node(name="check-only", verify=verify, cmd=None),
        ]

        with mock.patch.object(atcli_sandbox, "Sandbox",
                               side_effect=AssertionError("dry-run 不应构造沙箱")), \
                mock.patch.object(eng.Ctx, "record", forbidden_record):
            ok, rep, ctx, out = self.build(
                nodes, ["plain", "sb", "check-only"], ctx=eng.Ctx(dry=True))

        self.assertTrue(ok, rep)
        self.assertEqual(rep["failed"], [])
        self.assertEqual(verify_calls, [], "dry-run 不应执行额外校验")
        self.assertEqual(record_calls, [], "dry-run 不应 record")
        self.assertIn("plain", rep["executed"])
        self.assertIn("sb", rep["executed"])
        self.assertIn("[dry-run]", out)

        # 命令没有执行、沙箱没有建立、缓存状态没有写入
        self.assertFalse(os.path.exists(self.path("plain.out")))
        self.assertFalse(os.path.exists(self.path("sb.out")))
        self.assertFalse(os.path.exists(self.path(".atcache", "sandbox")))
        self.assertFalse(os.path.exists(self.path(eng.STATE_FILE)))

    def test_dry_run_succeeds_when_outputs_do_not_exist(self):
        """检查缺少输出文件时的只读预览。"""
        node = eng.Node(
            name="fresh",
            outputs=["fresh.out"],
            cmd=lambda c: _py(
                "import pathlib; pathlib.Path('fresh.out').write_bytes(b'F')"),
        )
        ok, rep, _, out = self.build([node], ["fresh"], ctx=eng.Ctx(dry=True))
        self.assertTrue(ok, rep)
        self.assertEqual(rep["executed"], ["fresh"])
        self.assertIn("[dry-run]", out)
        self.assertFalse(os.path.exists(self.path("fresh.out")))


if __name__ == "__main__":
    unittest.main(verbosity=2)
