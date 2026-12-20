"""Compare actual -check and -exe diagnostics, with and without -pro."""
import os
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
CASES = ROOT / 'engineering' / 'cases'
CC = Path(os.environ.get('ATL_TEST_CC') or ROOT / 'AT-V2.exe').resolve()
NEGATIVE = {
	'fail_dead_if': '未声明的值',
	'fail_dead_else': '不存在的函数',
	'fail_dead_loop': '除数为常量\x200',
	'fail_empty_call_arg': '未声明的实参',
	'fail_missing_base': '父类「缺少的父类」未定义',
	'fail_cycle': '循环继承',
}
POSITIVE = {
	'pass_dynamic_divisor': ['42'],
	'pass_empty_class': ['42'],
	'pass_pro_effects': ['arg', '42'],
	'pass_builtin_shadow': ['R=7', 'S=9'],
}


class SemanticMatrix(unittest.TestCase):
	def setUp(self):
		work = tempfile.TemporaryDirectory(prefix='at-sem-')
		self.addCleanup(work.cleanup)
		self.folder = Path(work.name)

	def invoke(self, *cmd, timeout=12):
		return subprocess.run(cmd, cwd=self.folder, capture_output=True, stdin=subprocess.DEVNULL,
							 timeout=timeout, text=True, encoding='utf-8', errors='replace')

	def test_semantic_contracts(self):
		self.assertEqual({p.stem for p in (CASES / 'semantic').glob('*.at')},
						 set(NEGATIVE) | set(POSITIVE))
		for name in (*NEGATIVE, *POSITIVE):
			source = CASES / 'semantic' / (name + '.at')
			for pro in ((), ('-pro',)):
				for action in ('-check', '-exe'):
					with self.subTest(name=name, flags=pro, action=action):
						out = self.folder / (name + action + ''.join(pro) + '.exe')
						p = self.invoke(CC, action, *pro, source, '-out=' + out.name,
										timeout=2 if name == 'fail_cycle' else 12)
						self.assertNotIn('generated assembly', p.stdout)
						if name in NEGATIVE:
							self.assertFalse(out.exists(), '错误输入不得产出可执行文件')
							self.assertEqual(p.returncode,1, p.stderr)
							self.assertIn('[语义错误]', p.stderr)
							self.assertIn(NEGATIVE[name], p.stderr)
							continue
						self.assertEqual(p.returncode,0, p.stderr)
						if action == '-check':
							self.assertFalse(out.exists())
							continue
						self.assertTrue(out.exists())
						r = self.invoke(out)
						self.assertEqual(r.returncode,0, r.stderr)
						self.assertEqual(r.stdout.splitlines(), POSITIVE[name])

	def test_invalid_inputs_are_not_linked(self):
		(self.folder / 'tiny.obj').write_bytes(b'not an object')
		(self.folder / 'main.at').write_text('打印(42);', encoding='utf-8')
		for i, (cmd, diagnostic) in enumerate([
			(('-obj', 'absent.asm'), '汇编错误'),
			(('-al', 'absent.asm'), '汇编错误'),
			(('-link', 'tiny.obj'), '链接错误'),
			(('-exe', 'main.at', 'tiny.obj'), '链接错误'),
		]):
			with self.subTest(cmd=cmd):
				out = self.folder / f'output-{i}.exe'
				p = self.invoke(CC, *cmd, '-out=' + out.name)
				self.assertFalse(out.exists())
				self.assertEqual(p.returncode,1, p.stderr)
				self.assertIn(diagnostic, p.stderr)

	def test_ssa_invariants(self):
		p = self.invoke(CC, '-exe', CASES / 'ir/ssa_contract.at', '-out=ir.exe', timeout=90)
		self.assertEqual(p.returncode,0, p.stderr)
		r = self.invoke(self.folder / 'ir.exe')
		self.assertEqual(r.returncode,0, r.stderr)
		self.assertEqual(r.stdout.splitlines(), ['edges=2', 'phi=1', 'valid=0', 'duplicate-edge',
											 'wrong-dominance', 'undefined', 'store=2/0'])

	def test_direct_call_preserves_boxed_arguments(self):
		source = CASES / 'ir/direct_arguments.at'
		for i, flags in enumerate([(), ('-O0',), ('-ir-ssa-slot',), ('-ir-ssa-check',),
								   ('-textfn=irf_direct_arguments',)]):
			with self.subTest(flags=flags):
				out = self.folder / f'args-{i}.exe'
				p = self.invoke(CC, '-exe', '-nofastfn', '-dumpasm', *flags, source, '-out=' + out.name)
				self.assertEqual(p.returncode, 0, p.stderr)
				if '-textfn=irf_direct_arguments' in flags:
					self.assertIn('func irf_direct_arguments =====', p.stdout)
				else:
					self.assertEqual(p.stdout.count('; ---- IR 发射:'), 1)
					self.assertNotIn('func irf_direct_arguments =====', p.stdout)
					self.assertEqual(p.stdout.count('; call-internal '), 2)
				r = self.invoke(out)
				self.assertEqual(r.returncode, 0, r.stderr)
				self.assertEqual(r.stderr, '')
				self.assertEqual(r.stdout.splitlines(), ['args=literal:7:end', 'args=leftright:8:尾', 'ret=42'])


if __name__ == '__main__':
	unittest.main()
