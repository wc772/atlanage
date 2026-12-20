"""在验收临时目录中打包、试运行并回滚编译器与应用运行时。没有安装入口。"""
from __future__ import annotations

from contextlib import contextmanager
import hashlib
import json
from pathlib import Path
import shutil
from zipfile import ZIP_DEFLATED, ZipFile, ZipInfo

if __package__:
	from . import amm_gate, runtime_suite
	from .candidate import ROOT, digest
	from .guarded import logged
else:
	import amm_gate
	import runtime_suite
	from candidate import ROOT, digest
	from guarded import logged


FILES = ('AT-V2.exe', 'atl_rt.obj')


def check_pair(folder, expected):
	if {name: digest(folder / name) for name in FILES} != expected:
		raise ValueError(f'编译器与运行时指纹不匹配: {folder}')


def pack(path, cc, expected):
	manifest = json.dumps(expected, sort_keys=True, indent=2).encode() + b'\n'
	with ZipFile(path, 'x') as archive:
		for name, src in zip(FILES, (cc, cc.with_name('atl_rt.obj'))):
			archive.writestr(ZipInfo(name), src.read_bytes(), compress_type=ZIP_DEFLATED)
		archive.writestr(ZipInfo('SHA256.json'), manifest)


def unpack(path, folder, expected):
	with ZipFile(path) as archive:
		if sorted(archive.namelist()) != sorted((*FILES, 'SHA256.json')):
			raise ValueError('候选包内文件缺失、重复或超出白名单')
		if json.loads(archive.read('SHA256.json')) != expected:
			raise ValueError('候选包清单与验收结果不匹配')
		folder.mkdir()
		for name in FILES:
			data = archive.read(name)
			if hashlib.sha256(data).hexdigest() != expected[name]:
				raise ValueError(f'候选包内容不匹配: {name}')
			(folder / name).write_bytes(data)


@contextmanager
def activate(work):
	# 同卷切换整个目录。第二步失败也要恢复备份，避免留下新旧 ABI 混合的目录。
	live, previous = work / 'live', work / 'previous'
	live.rename(previous)
	try:
		(work / 'staged').rename(live)
		yield live
	finally:
		if live.exists():
			live.rename(work / 'tested')
		previous.rename(live)


def smoke(work, label, case=None):
	folder = work / label
	folder.mkdir()
	source = folder / 'main.at'
	if case:
		shutil.copy2(runtime_suite.CASES_DIR / case.entry, source)
		expected = case.expect
	else:
		source.write_text('打印(6 * 7);\n', encoding='utf-8')
		expected = ('42',)
	cc = work / 'live' / 'AT-V2.exe'
	build = logged(folder, 'build', [cc, '-exe', 'main.at', '-out=main.exe'], limit_mib=1024, timeout=60)
	if build['rc']:
		raise ValueError(f'演练编译失败: {folder}')
	result = logged(folder, 'run', [folder / 'main.exe'], limit_mib=192, timeout=15)
	out = folder / 'run.out'
	if (result['rc'] or out.stat().st_size > 65536 or out.with_suffix('.err').stat().st_size or
			tuple(out.read_text(encoding='utf-8').splitlines()) != expected):
		raise ValueError(f'演练运行结果不符: {folder}')
	return digest(folder / 'main.exe')


def rehearse(parent: Path, cc: Path, before: dict, *, trial=False) -> dict:
	work = parent.resolve() / ('pair-trial' if trial else 'rehearsal')
	if work.is_relative_to(ROOT):
		raise ValueError('发布演练必须在仓库外运行')
	work.mkdir()
	live = work / 'live'
	live.mkdir()
	for name in FILES:
		shutil.copy2(ROOT / name, live / name)
	baseline = {name: before[name] for name in FILES}
	candidate = {'AT-V2.exe': before['candidate'], 'atl_rt.obj': before['runtime']}
	check_pair(live, baseline)
	first = smoke(work, 'baseline')
	path = work / ('atlanage-amm-trial-win64.zip' if trial else 'atlanage-candidate-win64.zip')
	pack(path, cc, candidate)
	unpack(path, work / 'staged', candidate)
	capture = next(case for case in runtime_suite.RUN_CASES if case.id == 'task_capture_snapshot')
	with activate(work):
		check_pair(live, candidate)
		tested = smoke(work, 'candidate', capture)
		amm = {}
		for name, pro in (('automatic', False), ('auto_batches', True)):
			case = next(c for c in amm_gate.CASES if c.name == name and not c.disable_auto)
			amm[name] = dict(pro=pro)
			amm_gate.exercise(live / 'AT-V2.exe', case, work / name, amm[name], pro=pro)
		check_pair(live, candidate)
	check_pair(live, baseline)
	last = smoke(work, 'rollback')
	check_pair(live, baseline)
	if first != last:
		raise ValueError('回滚后同一源程序的产物发生变化')
	return dict(archive=str(path), sha256=digest(path), files=candidate, amm=amm,
				baseline_exe=first, capture_exe=tested, rollback_exe=last)
