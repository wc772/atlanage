"""验证一个指定的候选和同目录的应用运行时；不安装，不扫描执行整个测试目录。"""
from __future__ import annotations

import argparse
import csv
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import time

if __package__:
	from . import guarded
	from .candidate import ROOT, digest, project
else:
	import guarded
	from candidate import ROOT, digest, project
import run_tests_native as native

# run_tests_native 的位置参数按子串匹配。使用完整白名单，不能用61_ 等会误选 GUI 的前缀。
NATIVE = (
	'01_变量声明', '02_数据类型', '03_运算符', '04_控制流', '05_循环', '06_函数', '07_类与继承',
	'09_字符串操作', '55_异常处理', '55_逻辑运算符中文', '57_字符串插值', '57_接口', '58_结果类型',
	'58_静态成员', '59_模式匹配', '59_空安全', '60_执行直到', '60_运算符重载', '61_泛型', '61_默认参数',
	'62_容器字符串方法', '62_联合类型', '63_字典遍历', '63_并发', '64_通道', '66_中文符号',
	'84_整数位运算边界', '85_整数除法截断', '86_数值数组', '87_循环内调用与全局提升', '88_循环长度提升',
)
BASE = ('AT-V2.exe', 'atl_rt.obj', 'atl_rt_boot.obj')
GATE_MIB = 3072
SEED_APP_MIB = 8192


def select_native(discovered):
	wanted = [name + '.at' for name in NATIVE]
	matched = [f for f in discovered if any(name in f for name in wanted)]
	if sorted(matched) != sorted(wanted) or native.repo_temp_paths_for(matched):
		raise ValueError('原生用例缺失、子串误选或包含仓库临时文件，拒绝执行')
	if not all(native.is_gate_case(f) for f in matched):
		raise ValueError('原生白名单不得包含手工、冻结或交互用例')
	return wanted


def audit_native(parent):
	paths = list(parent.glob('*/_结果.tsv'))
	if len(paths) !=1:
		raise ValueError('没有唯一的原生结果表')
	with paths[0].open(encoding='utf-8-sig', newline='') as fp:
		rows = list(csv.DictReader(fp, delimiter='\t', quoting=csv.QUOTE_NONE))
	if sorted(native.case_base(r['用例']) for r in rows) != sorted(NATIVE):
		raise ValueError('实际执行清单与原生白名单不一致')
	weak = [r['用例'] for r in rows if r['判定'] not in (native.PASS, native.NEG_PASS)]
	if weak:
		raise ValueError(f'存在失败、跳过或仅看退出码的用例：{weak}')
	return len(rows)


def hashes(cc):
	files = {name: ROOT / name for name in BASE}
	files.update(candidate=cc, runtime=cc.with_name('atl_rt.obj'))
	return {name: digest(path) if path.is_file() else None for name, path in files.items()}


def check_inputs(cc):
	base = cc.parent
	manifest = json.loads((base / 'inputs.json').read_text(encoding='utf-8'))
	for name in project.cc_inputs():
		if name != project.SEED and (manifest.get(name) != digest(ROOT / name)
				or digest(base / name) != manifest[name]):
			raise ValueError(f'编译源码版本不符: {name}')
	for name in ('boot/seed.exe', 'boot/atl_rt.obj', 'atl_rt.obj'):
		if manifest.get(name) != digest(base / name):
			raise ValueError(f'种子或运行时与构建记录不符: {name}')
	return manifest


def check_chain(stage1, cc, before):
	"""检查根种子 -> 第一代 -> 收敛候选的实际引导文件以及两次构建快照。"""
	first, second = check_inputs(stage1), check_inputs(cc)
	if stage1.parent == cc.parent or first['boot/seed.exe'] != before['AT-V2.exe']:
		raise ValueError('第一代必须由根种子在独立目录构建')
	if digest(stage1) != second['boot/seed.exe']:
		raise ValueError('候选引导种子不是指定的第一代')
	for manifest in (first, second):
		if manifest['boot/atl_rt.obj'] != before['atl_rt_boot.obj'] or manifest['atl_rt.obj'] != before['runtime']:
			raise ValueError('两代引导运行时或应用运行时不一致')
	return {'stage1': str(stage1), 'root': first['boot/seed.exe'], 'seed': second['boot/seed.exe'],
			'boot': first['boot/atl_rt.obj'], 'runtime': first['atl_rt.obj']}


def check_bootstrap(cc):
	"""不靠标记文件断言收敛；直接校验两代产物和当前编译器源码快照。"""
	base = cc.parent
	check_inputs(cc)
	pairs = [('cc.asm', 'next.asm', project.MIN_CC_ASM),
			 ('cc.obj', 'next.obj', project.MIN_CC_OBJ), (cc.name, 'next.exe', project.MIN_CC_EXE)]
	fixed = {}
	for name, other, minimum in pairs:
		if name == other or (base / name).stat().st_size < minimum:
			raise ValueError(f'收敛产物无效: {name}')
		fixed[name] = digest(base / name)
		if fixed[name] != digest(base / other):
			raise ValueError(f'未收敛: {name} != {other}')
	return fixed


def gates(cc, work, repeat, seeds, *, cross=False):
	cases = select_native(native.discover_cases())
	yield 'accept', ['_accept.py', '--fast', '--json', work / 'accept.json']
	yield 'errors', ['_accept_errors.py', '--json', work / 'errors.json']
	yield 'pro', ['_r_pro_ab.py', '--cc', cc]
	for seed in seeds:
		yield f'diff-{seed}', ['engineering/differential.py', '--cc', cc, '--out', work / 'diff', '--seed', str(seed)]
	yield 'runtime', ['engineering/runtime_suite.py', '--cc', cc, '--out', work / 'runtime', '--repeat', str(repeat)]
	yield 'amm', ['engineering/amm_gate.py', '--cc', cc, '--out', work / 'amm',
				  '--repeat', str(min(repeat, 100))]
	yield 'modules', ['engineering/module_incremental.py', '--cc', cc, '--base-dir', work / 'modules']
	app = ['engineering/app_suite.py', '--cc', cc, '--tool-cc', cc, '--out', work / 'app']
	if cross:
		app.append('--seed')
		yield 'c-runtime', ['engineering/c_runtime_gate.py', '--cc', cc, '--repeat', str(repeat)]
	yield 'app', app
	yield 'native', ['run_tests_native.py', '--cc', cc, '--out', work / 'native', '--jobs', '1', *cases]
	yield 'pytest', ['-m', 'pytest', '-q', '-p', 'no:cacheprovider', '--tb=short', '-rs',
					 'tests_engineering', 'engineering/test_incremental.py']


def verify(args):
	cc = args.cc.resolve(strict=True)
	stage1 = getattr(args, 'rehearse_from', None)
	trial = getattr(args, 'trial_pair', False)
	if stage1 and trial:
		raise ValueError('试用包和根种子发布演练互斥')
	if stage1 or trial:
		if not args.cross or not args.check_bootstrap:
			raise ValueError('打包前要求同时启用 --check-bootstrap --cross')
	if args.cross and guarded.effective_limit(SEED_APP_MIB) < SEED_APP_MIB:
		raise ValueError(f'--cross 的旧种子固定提交 8,000,000,000 字节，外层作业上限需至少 {SEED_APP_MIB} MiB；'
						 '内存不足时请去掉 --cross 和打包选项')
	if stage1:
		stage1 = stage1.resolve(strict=True)
	if not cc.is_file() or not cc.with_name('atl_rt.obj').is_file():
		raise ValueError('应指定候选 exe，且同目录需要配套的 atl_rt.obj')
	if args.repeat <=0:
		raise ValueError('重复次数必须为正数')
	parent = args.out.resolve()
	if parent.is_relative_to(ROOT):
		raise ValueError('--out 必须在仓库外')
	parent.mkdir(parents=True, exist_ok=True)
	work = Path(tempfile.mkdtemp(prefix='at-verify-', dir=parent))
	print(work, flush=True)
	env = dict(os.environ, ATL_TEST_CC=str(cc), ATL_TEST_REAL_CC=str(cc), PYTHONUTF8='1',
			 PYTHONDONTWRITEBYTECODE='1', TEMP=str(work), TMP=str(work), TMPDIR=str(work))
	env.pop('ATL_ACCEPT_SELFHOST_SRC', None)
	before = hashes(cc)
	if not all(before.values()):
		raise ValueError('缺少基线或候选文件')
	report = dict(cc=str(cc), before=before, gates=[], ok=False, bootstrap=None)
	out = work / 'summary.json'
	def save():
		out.write_text(json.dumps(report, ensure_ascii=False, indent=2) + '\n', encoding='utf-8')
	try:
		if args.check_bootstrap:
			report['bootstrap'] = check_bootstrap(cc)
			if stage1:
				report['chain'] = check_chain(stage1, cc, before)
			build = [sys.executable, '-B', ROOT / 'engineering/runtime_candidate.py', '--seed', cc, '--out', work]
			report['runtime_job'] = guarded.logged(work, 'rebuild', build, limit_mib=2048, timeout=300, env=env)
			objects = list(work.glob('runtime-*/atl_rt.obj'))
			if report['runtime_job']['rc'] or len(objects) != 1:
				raise ValueError(f'运行时重建失败或产物不唯一，请检查 {work / "rebuild.err"}')
			rebuilt = objects[0]
			report['bootstrap']['runtime'] = digest(rebuilt)
			if report['bootstrap']['runtime'] != before['runtime']:
				raise ValueError('候选配套运行时与当前源码重建产物不一致')
		seeds = list(dict.fromkeys(args.seed or [20261213]))
		for name, argv in gates(cc, work, args.repeat, seeds, cross=args.cross):
			cmd = [sys.executable, '-B', *map(str, argv)]
			start = time.monotonic()
			rec = dict(name=name, command=cmd, rc=None, ok=False)
			report['gates'].append(rec)
			save()
			try:
				limit = SEED_APP_MIB if name == 'app' and args.cross else GATE_MIB
				rec['job'] = guarded.logged(work, name, cmd, cwd=ROOT, env=env, limit_mib=limit, timeout=1800)
				rec['rc'] = rec['job']['rc']
				if name == 'native':
					rec['asserted'] = audit_native(work / 'native')
				rec['ok'] = rec['rc'] == 0
			except (OSError, ValueError, KeyError, subprocess.TimeoutExpired) as exc:
				rec['error'] = str(exc)
			rec['seconds'] = round(time.monotonic() - start,3)
			print(name, 'PASS' if rec['ok'] else 'FAIL', rec['seconds'], rec.get('error', ''), flush=True)
			save()
			if hashes(cc) != before:
				raise ValueError('验收过程中基线或候选发生变化，立即停止')
		if args.check_bootstrap:
			check_bootstrap(cc)
		passed = bool(report['gates']) and all(g['ok'] for g in report['gates'])
		if (stage1 or trial) and passed:
			if __package__:
				from .rehearsal import rehearse
			else:
				from rehearsal import rehearse
			if stage1:
				if check_chain(stage1, cc, before) != report['chain']:
					raise ValueError('验收期间引导链发生变化')
				report['rehearsal'] = rehearse(work, cc, before)
				print('rehearsal PASS:', report['rehearsal']['archive'], flush=True)
			else:
				report['pair_trial'] = rehearse(work, cc, before, trial=True)
				print('pair trial only (no root chain):', report['pair_trial']['archive'], flush=True)
		report['ok'] = passed
	finally:
		report['after'] = hashes(cc)
		report['ok'] = report['ok'] and report['after'] == before
		save()
		print('report:', out, flush=True)
	return int(not report['ok'])


if __name__ == '__main__':
	cli = argparse.ArgumentParser(description=__doc__)
	cli.add_argument('--cc', type=Path, required=True)
	cli.add_argument('--out', type=Path, default=Path(tempfile.gettempdir()))
	cli.add_argument('--repeat', type=int, default=1, help='单文件运行时用例重复次数')
	cli.add_argument('--seed', action='append', type=int, help='差分随机种子，可重复指定')
	cli.add_argument('--check-bootstrap', action='store_true', help='核对相邻两代 ASM/OBJ/EXE，重建并核对应用运行时')
	cli.add_argument('--cross', action='store_true', help='另测 C运行时及旧种子的应用前端，需 MinGW GCC 和 NASM')
	cli.add_argument('--trial-pair', action='store_true',
					 help='仅在临时目录演练候选试用包、自动回收与回滚；不认证根种子引导链')
	cli.add_argument('--rehearse-from', type=Path, metavar='STAGE1',
					 help='核对根种子引导链；跨链验收通过后在临时目录演练打包、切换和回滚')
	try:
		sys.exit(verify(cli.parse_args()))
	except (OSError, ValueError, MemoryError, subprocess.TimeoutExpired) as exc:
		cli.error(str(exc))
