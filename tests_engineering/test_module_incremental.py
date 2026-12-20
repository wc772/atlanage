#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""检查模块增量构建、依赖变化和缓存行为。"""

import json
import os
import shutil
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parent
ENGINEERING = REPO / "engineering"
for path in (str(REPO), str(ENGINEERING)):
    if path not in sys.path:
        sys.path.insert(0, path)

import module_incremental as mi  # noqa: E402


def _brief(res):
    try:
        text = json.dumps(res, ensure_ascii=False)
    except Exception:
        text = repr(res)
    return text[:3000]


class CcResolutionTests(unittest.TestCase):
    def test_cli_beats_env(self):
        with tempfile.TemporaryDirectory() as td:
            cli = Path(td) / "cli.exe"
            env = Path(td) / "env.exe"
            cli.write_bytes(b"cli")
            env.write_bytes(b"env")
            self.assertEqual(
                mi.resolve_cc(str(cli), {"ATL_TEST_CC": str(env)}),
                str(cli.resolve()))

    def test_env_used_when_no_cli(self):
        with tempfile.TemporaryDirectory() as td:
            env = Path(td) / "env.exe"
            env.write_bytes(b"env")
            self.assertEqual(
                mi.resolve_cc(None, {"ATL_TEST_CC": str(env)}),
                str(env.resolve()))

    def test_missing_raises(self):
        with self.assertRaises(FileNotFoundError):
            mi.resolve_cc(str(REPO / "no-such-cc.exe"), {})

    def test_default_candidate_exists(self):
        if not mi.DEFAULT_CC.is_file():
            self.skipTest("默认候选不存在: %s" % mi.DEFAULT_CC)
        self.assertEqual(mi.resolve_cc(None, {}), str(mi.DEFAULT_CC.resolve()))


class InterfaceTests(unittest.TestCase):
    def test_graph_rejects_untracked_interfaces(self):
        eng = mi.eng
        leaf = eng.Node(name='leaf', outputs=['leaf.meta'])
        for deps, path, inputs, fn in [([], 'leaf.meta', ['leaf.meta'], str),
                                      (['leaf'], 'other.meta', ['other.meta'], str),
                                      (['leaf'], 'leaf.meta', [], str),
                                      (['leaf'], 'leaf.meta', ['leaf.meta'], None)]:
            with self.subTest(deps=deps, path=path, inputs=inputs, fn=fn):
                consumer = eng.Node(name='mid', deps=deps, inputs=inputs,
                                    interface_deps={'leaf': (path, fn)})
                with self.assertRaises(eng.BuildError):
                    eng.Graph([leaf, consumer])

    def test_public_signature_and_unknown_versions_are_not_ignored(self):
        with tempfile.TemporaryDirectory() as td:
            p = Path(td) / 'leaf.atmeta'

            def fingerprint(version=1, h='a', typ='i64'):
                p.write_bytes(f'ATMODULE|{version}\nHASH|{h}\nFUNC|f|L||{typ}|0\n'.encode())
                return mi.public_interface(p)

            self.assertEqual(fingerprint(), fingerprint(h='b'))
            self.assertNotEqual(fingerprint(), fingerprint(typ='f64'))
            self.assertNotEqual(fingerprint(2), fingerprint(2, h='b'))


class IncrementalChainTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.cc = mi.resolve_cc()

    def setUp(self):
        self.base = tempfile.mkdtemp(prefix="at-m6-test-")
        self.addCleanup(shutil.rmtree, self.base, True)

    def test_real_candidate_incremental_chain(self):
        res = mi.run_incremental(self.cc, base_dir=self.base)
        self.assertTrue(res["ok"], _brief(res))

        phases = res["phases"]
        full = phases["full_v1"]
        self.assertEqual(set(full["compile_executed"]), set(mi.COMPILE_NODES),
                         _brief(res))
        self.assertTrue(full["link_executed"], _brief(res))
        self.assertEqual(full["output"], "VALUE=10", _brief(res))

        second = phases["second"]
        self.assertEqual(second["compile_executed"], [], _brief(res))
        self.assertFalse(second["link_executed"], _brief(res))
        self.assertEqual(second["output"], "VALUE=10", _brief(res))

        leaf2 = phases["leaf_v2"]
        self.assertEqual(leaf2["output"], "VALUE=20", _brief(res))
        self.assertIn("leaf", leaf2["compile_executed"], _brief(res))
        self.assertTrue(leaf2["link_executed"], _brief(res))
        self.assertEqual(leaf2['compile_executed'], ['leaf'], _brief(res))
        self.assertEqual(phases['interface_v3']['compile_executed'], ['leaf', 'mid'], _brief(res))
        self.assertEqual(phases['interface_v3']['output'], 'VALUE=20', _brief(res))

        clean = phases["clean_v2"]
        self.assertEqual(clean["output"], "VALUE=20", _brief(res))
        self.assertEqual(leaf2["output"], clean["output"], _brief(res))

        bad_product = phases["bad_product"]
        self.assertEqual(bad_product["output"], "VALUE=20", _brief(res))
        self.assertIn("leaf", bad_product["compile_executed"], _brief(res))

        bad_state = phases["bad_state"]
        self.assertEqual(bad_state["output"], "VALUE=20", _brief(res))
        self.assertEqual(set(bad_state["compile_executed"]),
                         set(mi.COMPILE_NODES), _brief(res))
        self.assertTrue(bad_state["link_executed"], _brief(res))

        self.assertTrue(all(res["checks"].values()), _brief(res))


if __name__ == "__main__":
    unittest.main(verbosity=2)
