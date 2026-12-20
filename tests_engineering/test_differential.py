#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""检查差分测试的输入、结果比较和固定种子复现。"""
import contextlib
import importlib.util
import io
import json
import os
import shutil
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
ENGINEERING = ROOT / "engineering"
if str(ROOT) not in sys.path:
    sys.path.insert(0, str(ROOT))

GATE_PATH = ENGINEERING / "differential.py"
CC_PATH = Path(os.environ.get("ATL_TEST_CC") or ROOT / "AT-V2.exe").resolve()
CC_PRESENT = CC_PATH.is_file() and CC_PATH.stat().st_size > 0


def _load():
    spec = importlib.util.spec_from_file_location(
        "differential_under_test", GATE_PATH)
    module = importlib.util.module_from_spec(spec)
    sys.modules[spec.name] = module
    spec.loader.exec_module(module)
    return module


d = _load()


def _obs(variant, actual=None, compile_rc=0, run_rc=0, exe=True,
         ir_headers=(), text_headers=(), ssa_ok=(), ssa_bad=False,
         compile_timed=False, run_timed=False):
    return d.Observation(
        variant=variant,
        compile_rc=compile_rc,
        compile_timed_out=compile_timed,
        exe_exists=exe,
        run_rc=run_rc,
        run_timed_out=run_timed,
        actual_lines=list(actual if actual is not None else []),
        ir_headers=list(ir_headers),
        text_headers=set(text_headers),
        ssa_ok=list(ssa_ok),
        ssa_bad=ssa_bad,
    )


def _checks(checks):
    return {c["name"]: c for c in checks}


def _safe_rmtree(path):
    if not path:
        return
    target = Path(path).resolve()
    repo = ROOT.resolve()
    try:
        target.relative_to(repo)
        return                      # 不删仓库内路径
    except ValueError:
        pass
    shutil.rmtree(target, ignore_errors=True)


# 生成 / 独立预期 / 证据解析
class GenerationTests(unittest.TestCase):
    def test_same_seed_is_reproducible_and_different_seed_changes_source(self):
        a = d.generate(12345)
        b = d.generate(12345)
        c = d.generate(12346)
        self.assertEqual(a.source, b.source)
        self.assertEqual(a.expected, b.expected)
        self.assertEqual(a.groups, b.groups)
        self.assertNotEqual(a.source, c.source)
        self.assertEqual(len(a.groups), d.GROUPS)
        self.assertEqual(len(a.expected), 24)
        self.assertIn("主流程();", a.source)
        self.assertIn("irf_branch_g0", a.source)
        self.assertIn("irf_callloop_g0", a.source)
        self.assertIn("SIDE0=", a.source)

    def test_generated_groups_cover_branch_loop_params_and_bounds(self):
        program = d.generate(7)
        for group in program.groups:
            lows = [x for x in group.branch_inputs if x <= group.threshold]
            highs = [x for x in group.branch_inputs if x > group.threshold]
            self.assertTrue(lows, group)
            self.assertTrue(highs, group)
            self.assertIn(0, group.branch_inputs)
            self.assertGreaterEqual(group.loop_n, 3)
            self.assertLessEqual(group.loop_n, 7)
            self.assertLessEqual(max(abs(x) for x in group.branch_inputs), 16)
        # 边界：所有生成常量都不大，避免溢出/超时主导差分。
        for group in program.groups:
            self.assertLessEqual(group.pos_mul, 3)
            self.assertLessEqual(group.neg_mul, 3)
            self.assertLessEqual(group.mix_mul, 5)

    def test_expected_values_are_independent_of_compiler_output(self):
        program = d.generate(99)
        expected = list(program.expected)
        for group in program.groups:
            i = group.index
            for bi, x in enumerate(group.branch_inputs):
                if x > group.threshold:
                    want = x * group.pos_mul + group.pos_add
                else:
                    want = (0 - x) * group.neg_mul + group.neg_add
                self.assertIn("G%d_B%d=%d" % (i, bi, want), expected)
            loop_value = group.loop_seed
            for step in range(group.loop_n):
                loop_value += step
            loop_value = loop_value * group.loop_mul + group.loop_add
            self.assertIn("G%d_L=%d" % (i, loop_value), expected)
            callloop = 0
            for step in range(group.loop_n):
                if step > 1:
                    if step > group.threshold:
                        callloop += step * group.pos_mul + group.pos_add
                    else:
                        callloop += (0 - step) * group.neg_mul + group.neg_add
                else:
                    callloop += step
            self.assertIn("G%d_C=%d" % (i, callloop), expected)
            mix = ((group.mix_x + group.mix_y) * group.mix_mul
                   - group.mix_x * group.mix_y)
            if mix < 0:
                mix = 0 - mix
            self.assertIn("G%d_M=%d" % (i, mix), expected)
            self.assertIn("SIDE%d=%d" % (i, group.side_x), expected)
            self.assertIn("G%d_S=%d"
                          % (i, group.side_x + group.side_add), expected)

    def test_rng_is_deterministic(self):
        rng = d.Rng(0)
        first = rng.next_u64()
        rng2 = d.Rng(0)
        self.assertEqual(first, rng2.next_u64())
        self.assertNotEqual(first, d.Rng(1).next_u64())


class EvidenceParsingTests(unittest.TestCase):
    def test_parse_ir_and_text_headers(self):
        asm = (
            "; ---- IR 发射: __atl_func_1 (nvregs=9, opt=2, ...) ----\n"
            "    push rbp\n"
            "; ===== func irf_branch_g0 =====\n"
            "; ===== func irf_branch_g0 __fast (raw_mode) =====\n"
            "; ===== func 主流程 =====\n"
        )
        ir, text = d.parse_assembly(asm)
        self.assertEqual(ir, [
            "; ---- IR 发射: __atl_func_1 (nvregs=9, opt=2, ...) ----"])
        self.assertIn("irf_branch_g0", text)
        self.assertIn("主流程", text)

    def test_parse_ir_header_opt_and_inregs(self):
        fields = d.parse_ir_header_fields(
            "; ---- IR 发射: __atl_func_1 (nvregs=29, opt=0, "
            "入寄存器=0, 溢出=0, ...) ----")
        self.assertEqual(fields, {"opt": 0, "in_regs": 0})
        fields = d.parse_ir_header_fields(
            "; ---- IR 发射: __atl_func_1 (nvregs=29, opt=2, "
            "入寄存器=15, 溢出=0, ...) ----")
        self.assertEqual(fields, {"opt": 2, "in_regs": 15})
        self.assertEqual(d.parse_ir_header_fields("garbage"),
                         {"opt": None, "in_regs": None})

    def test_parse_ssa_ok_and_bad(self):
        err = ("[ir-ssa-check] OK 函数=irf_branch_g0\n"
               "[ir-ssa-check] OK 函数=irf_loop_g0\n")
        ok, bad = d.parse_ssa_check(err)
        self.assertEqual(ok, ["irf_branch_g0", "irf_loop_g0"])
        self.assertFalse(bad)
        ok2, bad2 = d.parse_ssa_check(
            "[ir-ssa-check] 未定义的 use: 函数=irf_x 块=B0 指令=add vreg=v9\n")
        self.assertFalse(ok2)
        self.assertTrue(bad2)


# 判定层：预期错 / 缺证据 / 编译运行失败都必须红
class JudgeTests(unittest.TestCase):
    def setUp(self):
        self.program = d.generate(2026)
        self.specs = {v.id: v for v in d.variants(self.program.target)}

    def check(self, spec, obs, baseline=None):
        return _checks(d.judge_variant(self.program, spec, obs, baseline))

    def test_expected_mismatch_fails_even_if_all_variants_are_equal(self):
        wrong = tuple("WRONG" for _ in self.program.expected)
        checks = self.check(self.specs["default"],
                            _obs(self.specs["default"], actual=wrong))
        self.assertFalse(checks["独立预期匹配"]["ok"])
        checks2 = self.check(self.specs["Flash1"],
                             _obs(self.specs["Flash1"], actual=wrong))
        self.assertFalse(checks2["独立预期匹配"]["ok"])

    def test_compile_failure_is_red(self):
        checks = self.check(
            self.specs["default"],
            _obs(self.specs["default"], compile_rc=1, exe=False))
        self.assertFalse(checks["编译退出0"]["ok"])
        self.assertFalse(checks["产物存在且非空"]["ok"])
        self.assertFalse(checks["运行退出0"]["ok"])

    def test_run_timeout_or_nonzero_is_red(self):
        expected = self.program.expected
        checks = self.check(
            self.specs["default"],
            _obs(self.specs["default"], actual=expected, run_timed=True))
        self.assertFalse(checks["运行退出0"]["ok"])
        checks = self.check(
            self.specs["default"],
            _obs(self.specs["default"], actual=expected, run_rc=7))
        self.assertFalse(checks["运行退出0"]["ok"])

    def test_forced_ir_requires_ir_header(self):
        expected = self.program.expected
        spec = self.specs["IR_ssa_forced"]
        checks = self.check(spec, _obs(spec, actual=expected))
        self.assertFalse(checks["IR 命中"]["ok"])
        checks = self.check(spec, _obs(spec, actual=expected,
                                       ir_headers=["; ---- IR 发射: x ----"]))
        self.assertTrue(checks["IR 命中"]["ok"])

    def test_ir_ssa_slot_requires_opt0_and_zero_inregs(self):
        spec = self.specs["IR_ssa_slot"]
        expected = self.program.expected
        bad = _obs(spec, actual=expected, ir_headers=[
            "; ---- IR 发射: x (nvregs=29, opt=2, 入寄存器=15, 溢出=0) ----"])
        checks = self.check(spec, bad)
        self.assertFalse(checks["全栈槽 opt=0"]["ok"])
        self.assertFalse(checks["全栈槽 入寄存器=0"]["ok"])

        good = _obs(spec, actual=expected, ir_headers=[
            "; ---- IR 发射: x (nvregs=29, opt=0, 入寄存器=0, 溢出=0) ----",
            "; ---- IR 发射: y (nvregs=33, opt=0, 入寄存器=0, 溢出=6) ----",
        ])
        checks = self.check(spec, good)
        self.assertTrue(checks["全栈槽 opt=0"]["ok"])
        self.assertTrue(checks["全栈槽 入寄存器=0"]["ok"])

        mixed = _obs(spec, actual=expected, ir_headers=[
            "; ---- IR 发射: x (nvregs=29, opt=0, 入寄存器=0, 溢出=0) ----",
            "; ---- IR 发射: y (nvregs=33, opt=2, 入寄存器=9, 溢出=0) ----",
        ])
        checks = self.check(spec, mixed)
        self.assertFalse(checks["全栈槽 opt=0"]["ok"])
        self.assertFalse(checks["全栈槽 入寄存器=0"]["ok"])

    def test_ssa_check_requires_target_ok_and_no_bad(self):
        spec = self.specs["IR_ssa_check_forced"]
        expected = self.program.expected
        checks = self.check(spec, _obs(
            spec, actual=expected, ir_headers=["; ---- IR 发射: x ----"],
            ssa_ok=[]))
        self.assertFalse(checks["SSA 自检通过"]["ok"])
        checks = self.check(spec, _obs(
            spec, actual=expected, ir_headers=["; ---- IR 发射: x ----"],
            ssa_ok=[self.program.target]))
        self.assertTrue(checks["SSA 自检通过"]["ok"])
        checks = self.check(spec, _obs(
            spec, actual=expected, ir_headers=["; ---- IR 发射: x ----"],
            ssa_ok=[self.program.target], ssa_bad=True))
        self.assertFalse(checks["SSA 自检通过"]["ok"])

    def test_textfn_requires_target_text_and_ir_baseline_not_text(self):
        spec = self.specs["Textfn"]
        expected = self.program.expected
        checks = self.check(spec, _obs(
            spec, actual=expected, ir_headers=["; ---- IR 发射: x ----"],
            text_headers=[self.program.target]), baseline=False)
        self.assertTrue(checks["textfn 目标走 text"]["ok"])
        self.assertTrue(checks["IR 基线目标未走 text"]["ok"])

        checks = self.check(spec, _obs(
            spec, actual=expected, ir_headers=["; ---- IR 发射: x ----"],
            text_headers=[]), baseline=False)
        self.assertFalse(checks["textfn 目标走 text"]["ok"])

        checks = self.check(spec, _obs(
            spec, actual=expected, ir_headers=["; ---- IR 发射: x ----"],
            text_headers=[self.program.target]), baseline=True)
        self.assertFalse(checks["IR 基线目标未走 text"]["ok"])


# CLI / 隔离 / 失败保留
class CliTests(unittest.TestCase):
    def test_list_needs_no_compiler_and_lists_all_flags(self):
        out = io.StringIO()
        with mock.patch.object(d, "resolve_cc",
                               side_effect=AssertionError("--list 不应找编译器")), \
                contextlib.redirect_stdout(out):
            self.assertEqual(d.main(["--list"]), 0)
        text = out.getvalue()
        for token in ("-O0 -Flash=0", "-Flash=1", "-Flash=3", "-pro",
                      "-ir-ssa", "-ir-ssa-slot", "-ir-ssa-check",
                      "-textfn=irf_branch_g0", "groups=3", "stack-slot"):
            self.assertIn(token, text)

    def test_out_inside_repo_is_rejected(self):
        out = io.StringIO()
        with mock.patch.object(d, "resolve_cc", return_value=Path("fake-cc.exe")), \
                contextlib.redirect_stdout(out):
            rc = d.main(["--out", str(ROOT / "temp" / "diff-should-not-write"),
                         "--quiet"])
        self.assertEqual(rc, 2)
        payload = json.loads(out.getvalue())
        self.assertFalse(payload["ok"])
        self.assertIn("仓库", payload["error"])

    def test_missing_compiler_is_clean_config_error(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = d.main(["--cc", "no-such-differential-cc.exe", "--quiet"])
        self.assertEqual(rc, 2)
        payload = json.loads(out.getvalue())
        self.assertFalse(payload["ok"])
        self.assertIn("找不到 --cc", payload["error"])

    def test_run_dirs_are_unique_and_outside_repo(self):
        parent = Path(tempfile.mkdtemp(prefix="diff-runs-"))
        self.addCleanup(_safe_rmtree, parent)
        one = d.make_run_dir(parent, 1)
        two = d.make_run_dir(parent, 1)
        self.assertNotEqual(one, two)
        self.assertTrue(one.is_dir() and two.is_dir())
        self.assertFalse(d._inside(one, ROOT))

    def test_compile_failure_keeps_source_result_and_repro(self):
        parent = Path(tempfile.mkdtemp(prefix="diff-fail-"))
        self.addCleanup(_safe_rmtree, parent)
        fake_cc = parent / "fake-cc.exe"
        fake_cc.write_bytes(b"MZ")
        out = io.StringIO()
        with mock.patch.object(d, "resolve_cc", return_value=fake_cc), \
                mock.patch.object(d, "_run_proc",
                                  return_value=(1, "", "fake compile boom", False)), \
                contextlib.redirect_stdout(out):
            rc = d.main(["--seed", "5", "--out", str(parent), "--quiet"])
        self.assertEqual(rc, 1)
        payload = json.loads(out.getvalue())
        self.assertFalse(payload["ok"])
        self.assertTrue(payload["failures"])
        source = Path(payload["source"])
        self.assertTrue(source.is_file(), "失败必须保留源码")
        self.assertEqual(source.read_text(encoding="utf-8"),
                         d.generate(5).source)
        self.assertTrue(Path(payload["result_json"]).is_file())
        self.assertTrue((Path(payload["out_dir"]) / "repro.json").is_file())
        self.assertTrue(payload["repro"]["compile_cmd"])
        self.assertIn("fake compile boom",
                      payload["variants"][0]["compile_stderr"])


# 真实编译器轻量冒烟（固定 seed；不是 --all/自举）
@unittest.skipUnless(CC_PRESENT, "仓库根缺少可用编译器 AT-V2.exe")
class IntegrationTests(unittest.TestCase):
    def test_real_seed_smoke_has_independent_expected_and_ir_evidence(self):
        parent = Path(tempfile.mkdtemp(prefix="diff-real-"))
        self.addCleanup(_safe_rmtree, parent)
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            rc = d.main(["--seed", "424242", "--out", str(parent),
                         "--cc", str(CC_PATH), "--quiet"])
        self.assertEqual(rc, 0, out.getvalue()[-3000:])
        payload = json.loads(out.getvalue())

        self.assertEqual(payload["seed"], 424242)
        self.assertEqual(len(payload["variants"]), len(d.variants()))
        self.assertEqual(len(payload["expected"]), 24)

        for variant in payload["variants"]:
            self.assertEqual(variant["compile_rc"], 0, variant["id"])
            self.assertEqual(variant["run_rc"], 0, variant["id"])
            self.assertTrue(variant["expected_match"], variant["id"])
            self.assertTrue(variant["cross_match"], variant["id"])

        evidence = payload["evidence"]
        self.assertGreater(evidence["ir_hits_total"], 0)
        self.assertGreater(evidence["ssa_ok_total"], 0)
        self.assertTrue(evidence["ssa_check_ok"])
        self.assertFalse(evidence["ir_baseline_target_text"])
        self.assertTrue(evidence["textfn_target_text"])
        by_id = {v["id"]: v for v in payload["variants"]}
        for vid in ("IR_ssa", "IR_ssa_slot", "IR_ssa_check",
                    "IR_ssa_forced", "IR_ssa_slot_forced",
                    "IR_ssa_check_forced", "Textfn"):
            self.assertGreater(len(by_id[vid]["ir_headers"]), 0, vid)
            self.assertIn(vid, evidence["ir_variants_with_hits"])
        for vid in ("IR_ssa_check", "IR_ssa_check_forced"):
            self.assertIn(d.TARGET_FUNCTION, by_id[vid]["ssa_ok"], vid)

        slot_fields = {
            vid: by_id[vid]["ir_header_fields"]
            for vid in ("IR_ssa_slot", "IR_ssa_slot_forced")
        }
        slot_ok = (evidence.get("slot_assertion_ok") is True
                   and all(fields for fields in slot_fields.values())
                   and all(all(item["opt"] == 0 and item["in_regs"] == 0
                               for item in fields)
                           for fields in slot_fields.values()))
        self.assertTrue(payload["ok"])
        self.assertEqual(payload["failures"], [])
        self.assertTrue(payload["cross_ok"])
        self.assertTrue(slot_ok, slot_fields)

        run_dir = Path(payload["out_dir"])
        self.assertTrue(run_dir.is_dir())
        self.assertTrue((run_dir / "generated.at").is_file())
        self.assertTrue((run_dir / "result.json").is_file())
        self.assertFalse(d._inside(run_dir, ROOT))


if __name__ == "__main__":
    unittest.main()
