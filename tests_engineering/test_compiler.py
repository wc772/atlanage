"""Black-box contracts: use an isolated cwd, never replace the installed compiler."""
import concurrent.futures
import os
from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
CC = Path(os.environ.get('ATL_TEST_CC', ROOT / 'AT-V2.exe')).resolve()


class CompilerContracts(unittest.TestCase):
	def setUp(self):
		temp = tempfile.TemporaryDirectory(prefix='at-contract-')
		self.addCleanup(temp.cleanup)
		self.cwd = Path(temp.name)

	def invoke(self, *args):
		return subprocess.run(args, cwd=self.cwd, capture_output=True, timeout=30)

	def compile(self, stem, source, *args):
		path = self.cwd / (stem + '.at')
		path.write_text(source + '\n', encoding='utf-8')
		return self.invoke(CC, *args, path.name)

	def success(self, proc):
		self.assertEqual(proc.returncode,0, proc.stderr.decode('utf-8', 'replace')[-500:])
		return proc.stdout.replace(b'\r\n', b'\n')

	def test_dead_branch_diagnostics(self):
		for mode in ((), ('-pro',)):
			for stmt in ('如果(假){ 打印(不存在甲); };', '假如(假){ 打印(不存在甲); };'):
				with self.subTest(mode=mode, stmt=stmt):
					p = self.compile('dead', stmt + '打印(42);', '-exe', '-out=dead.exe', *mode)
					self.assertEqual(p.returncode,1, p.stderr)
					self.assertIn('不存在甲', p.stderr.decode('utf-8', 'replace'))
					self.assertFalse((self.cwd / 'dead.exe').exists())

	def test_empty_call_side_effect(self):
		src = '声明 消费(x){}; 声明 求值(){ 打印(17); 返回值 (2); }; 消费(求值()); 打印(42);'
		for i, mode in enumerate(((), ('-pro',))):
			with self.subTest(mode=mode):
				name = f'arg{i}.exe'
				self.success(self.compile('arg', src, '-exe', '-out=' + name, *mode))
				self.assertEqual(self.success(self.invoke(self.cwd / name)), b'17\n42\n')

	def test_unwritable_destination(self):
		p = self.compile('out', '打印(1);', '-exe', '-out=missing/program.exe')
		self.assertEqual(p.returncode,1, p.stderr)
		self.assertIn('missing', p.stderr.decode('utf-8', 'replace'))

	def test_semantic_error_no_assembly(self):
		p = self.compile('bad', '打印(不存在甲);')
		self.assertEqual(p.returncode,1, p.stderr)
		self.assertEqual(len(p.stdout),0)

	def test_shared_directory(self):
		def one(i):
			stem = 'unit' + str(i)
			name = stem + '.exe'
			self.success(self.compile(stem, f'打印({i});', '-exe', '-out=' + name))
			self.assertEqual(self.success(self.invoke(self.cwd / name)), f'{i}\n'.encode())
		with concurrent.futures.ThreadPoolExecutor(max_workers=2) as pool:
			list(pool.map(one, range(6)))
		self.assertFalse((self.cwd / '_b7_exe_tmp.obj').exists())

	def test_link_paths(self):
		body = '设 值 = [3,7]; 声明 加(x){ 返回值 x +2; }; 打印(加(值.获取(1)));'
		asm = self.success(self.compile('route', body))
		(self.cwd / 'route.asm').write_bytes(asm)
		self.success(self.invoke(CC, '-obj', 'route.asm', '-out=route.obj'))
		self.success(self.invoke(CC, '-link', 'route.obj', '-out=split.exe'))
		self.success(self.invoke(CC, '-al', 'route.asm', '-out=al.exe'))
		self.success(self.invoke(CC, '-exe', 'route.at', '-out=direct.exe'))
		for name in ('split.exe', 'al.exe', 'direct.exe'):
			self.assertEqual(self.success(self.invoke(self.cwd / name)), b'9\n')


if __name__ == '__main__':
	unittest.main()
