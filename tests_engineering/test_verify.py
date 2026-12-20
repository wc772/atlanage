"""检查工具链验证流程及产物完整性。"""
import csv
import json
from types import SimpleNamespace

import pytest

from engineering import verify as v


def test_native_selection_is_exact_and_closed():
	cases = v.native.discover_cases()
	chosen = v.select_native(cases)
	assert len(chosen) == len(set(chosen)) ==31
	assert '61_泛型.at' in chosen
	assert not any(x.startswith('161_') for x in chosen)
	for unsafe in (chosen[:-1], chosen + ['161_泛型.at']):
		with pytest.raises(ValueError):
			v.select_native(unsafe)


def test_native_rejects_exit_only_and_missing_rows(tmp_path):
	folder = tmp_path / 'run'
	folder.mkdir()
	rows = [[name + '.at', v.native.PASS] for name in v.NATIVE]
	def save(data):
		with (folder / '_结果.tsv').open('w', encoding='utf-8-sig', newline='') as f:
			writer = csv.writer(f, delimiter='\t')
			writer.writerow(('用例', '判定'))
			writer.writerows(data)
	save(rows)
	assert v.audit_native(tmp_path) == len(rows)
	for bad in (rows[:-1], rows + rows[:1], rows[:-1] + [[rows[-1][0], v.native.PASS_EXIT_ONLY]]):
		save(bad)
		with pytest.raises(ValueError):
			v.audit_native(tmp_path)


def test_wrong_bootstrap_bytes_do_not_pass(tmp_path, monkeypatch):
	root = tmp_path / 'root'
	root.mkdir()
	folder = tmp_path / 'candidate'
	(folder / 'boot').mkdir(parents=True)
	project = SimpleNamespace(SEED='seed.exe', cc_inputs=lambda: ['demo.at', 'seed.exe'],
							 MIN_CC_ASM=1, MIN_CC_OBJ=1, MIN_CC_EXE=1)
	monkeypatch.setattr(v, 'project', project)
	monkeypatch.setattr(v, 'ROOT', root)
	(root / 'demo.at').write_bytes(b'source')
	files = ['demo.at', 'boot/seed.exe', 'boot/atl_rt.obj', 'atl_rt.obj']
	for name in files:
		(folder / name).write_bytes(b'source')
	manifest = {name: v.digest(folder / name) for name in files}
	(folder / 'inputs.json').write_text(json.dumps(manifest), encoding='utf-8')
	for stem in ('cc.asm', 'cc.obj', 'candidate.exe', 'next.asm', 'next.obj', 'next.exe'):
		(folder / stem).write_bytes(b'compiled')
	cc = folder / 'candidate.exe'
	assert v.check_bootstrap(cc)[cc.name] == v.digest(cc)
	for path in (folder / 'next.obj', folder / 'next.exe', folder / 'next.asm',
				 root / 'demo.at', folder / 'demo.at', folder / 'atl_rt.obj'):
		before = path.read_bytes()
		path.write_bytes(b'changed')
		with pytest.raises(ValueError):
			v.check_bootstrap(cc)
		path.write_bytes(before)


def test_failed_subprocess_cannot_be_hidden(tmp_path, monkeypatch):
	cc = tmp_path / 'fake.exe'
	cc.write_bytes(b'not invoked')
	cc.with_name('atl_rt.obj').write_bytes(b'fake')
	args = SimpleNamespace(cc=cc, out=tmp_path, repeat=1, check_bootstrap=False, seed=[7], cross=False)
	def fake_gates(*args, **kwargs):
		yield 'first', ['-c', 'raise SystemExit(7)']
		yield 'last', ['-c', 'pass']
	monkeypatch.setattr(v, 'gates', fake_gates)
	assert v.verify(args) !=0
	report = json.loads(next(tmp_path.glob('at-verify-*/summary.json')).read_text(encoding='utf-8'))
	assert not report['ok']
	assert [row['rc'] for row in report['gates']] == [7,0]
	assert report['before'] == report['after']


def test_pair_trial_is_not_root_certification(tmp_path, monkeypatch):
	from engineering import rehearsal
	cc = tmp_path / 'cc.exe'
	cc.write_bytes(b'cc')
	rt = cc.with_name('atl_rt.obj')
	rt.write_bytes(b'rt')
	args = SimpleNamespace(cc=cc, out=tmp_path, repeat=1, seed=[7], trial_pair=True,
						   check_bootstrap=True, cross=True, rehearse_from=cc)
	with pytest.raises(ValueError, match='互斥'):
		v.verify(args)
	args.rehearse_from = None
	for args.cross, args.check_bootstrap in ((True, False), (False, True)):
		with pytest.raises(ValueError, match='--check-bootstrap --cross'):
			v.verify(args)
	args.cross = args.check_bootstrap = True
	monkeypatch.setenv('AT_ENGINEERING_JOB_MIB', '3072')
	with pytest.raises(ValueError, match='8192 MiB'):
		v.verify(args)
	assert not list(tmp_path.glob('at-verify-*'))
	monkeypatch.setenv('AT_ENGINEERING_JOB_MIB', '8192')
	monkeypatch.setattr(v, 'check_bootstrap', lambda cc: {})
	limits = {}
	def logged(work, name, cmd, **kw):
		limits[name] = kw['limit_mib']
		if name == 'rebuild':
			folder = work / 'runtime-test'
			folder.mkdir()
			(folder / rt.name).write_bytes(rt.read_bytes())
		return dict(rc=0, limit_mib=kw['limit_mib'])
	monkeypatch.setattr(v.guarded, 'logged', logged)
	monkeypatch.setattr(v, 'gates', lambda *a, **kw: [('smoke', []), ('app', [])])
	def trial(*a, trial):
		assert trial
		return {'archive': 'trial.zip'}
	monkeypatch.setattr(rehearsal, 'rehearse', trial)
	assert v.verify(args) == 0
	assert limits == {'rebuild': 2048, 'smoke': 3072, 'app': 8192}
	report = json.loads(next(tmp_path.glob('at-verify-*/summary.json')).read_text(encoding='utf-8'))
	assert report['ok'] and report['pair_trial']['archive'] == 'trial.zip'
	assert 'chain' not in report and 'rehearsal' not in report
