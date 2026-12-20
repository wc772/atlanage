"""候选包的校验依据在包外，任何试运行故障均应回滚。"""
import json
from zipfile import ZipFile

import pytest

from engineering import rehearsal as release
from engineering import verify


def pair(folder, version):
	folder.mkdir()
	for name in release.FILES:
		(folder / name).write_bytes(version + name.encode())
	return {name: release.digest(folder / name) for name in release.FILES}


def test_archive_reproducible_and_exact(tmp_path):
	source = tmp_path / 'source'
	expected = pair(source, b'new')
	a, b = tmp_path / 'a.zip', tmp_path / 'b.zip'
	for path in (a, b):
		release.pack(path, source / 'AT-V2.exe', expected)
	assert a.read_bytes() == b.read_bytes()
	release.unpack(a, tmp_path / 'staged', expected)
	release.check_pair(tmp_path / 'staged', expected)
	with ZipFile(b, 'a') as z:
		z.writestr('unexpected.obj', b'bad')
	with pytest.raises(ValueError, match='白名单'):
		release.unpack(b, tmp_path / 'bad', expected)


def test_archive_rejects_mismatched_manifest_and_payload(tmp_path):
	source = tmp_path / 'source'
	expected = pair(source, b'new')
	old = pair(tmp_path / 'old', b'old')
	for name, manifest in (('wrong-manifest', old), ('wrong-payload', expected)):
		archive = tmp_path / (name + '.zip')
		(source / 'atl_rt.obj').write_bytes(b'changed')
		release.pack(archive, source / 'AT-V2.exe', manifest)
		with pytest.raises(ValueError, match='不匹配'):
			release.unpack(archive, tmp_path / name, expected)


def test_activation_restores_both_files_after_failure(tmp_path):
	original = pair(tmp_path / 'live', b'old')
	with pytest.raises(FileNotFoundError):
		with release.activate(tmp_path):
			pytest.fail('missing stage activated')
	release.check_pair(tmp_path / 'live', original)
	new = pair(tmp_path / 'staged', b'new')
	with pytest.raises(RuntimeError, match='failed'):
		with release.activate(tmp_path) as live:
			release.check_pair(live, new)
			raise RuntimeError('candidate test failed')
	release.check_pair(tmp_path / 'live', original)
	release.check_pair(tmp_path / 'tested', new)


def test_trial_rolls_back_after_amm_failure(tmp_path, monkeypatch):
	root = tmp_path / 'root'
	before = pair(root, b'root')
	new = pair(tmp_path / 'candidate', b'candidate')
	before.update(candidate=new['AT-V2.exe'], runtime=new['atl_rt.obj'])
	work = tmp_path / 'pair-trial'
	monkeypatch.setattr(release, 'ROOT', root)
	monkeypatch.setattr(release, 'smoke', lambda *args: '42')
	def fail_amm(cc, case, folder, row, *, pro):
		assert cc == work / 'live' / 'AT-V2.exe'
		release.check_pair(cc.parent, new)
		assert case.loops and not case.disable_auto
		raise ValueError('AMM failure')
	monkeypatch.setattr(release.amm_gate, 'exercise', fail_amm)
	with pytest.raises(ValueError, match='AMM failure'):
		release.rehearse(tmp_path, tmp_path / 'candidate/AT-V2.exe', before, trial=True)
	release.check_pair(work / 'live', {key: before[key] for key in release.FILES})
	release.check_pair(work / 'tested', new)
	assert not (tmp_path / 'rehearsal').exists()


def test_chain_checks_real_seed_and_matching_runtime(tmp_path, monkeypatch):
	root = tmp_path / 'root'
	before = pair(root, b'root')
	before['atl_rt_boot.obj'] = release.digest(root / 'atl_rt.obj')
	monkeypatch.setattr(verify.project, 'cc_inputs', lambda: [])

	def build(name, seed):
		base = tmp_path / name
		(base / 'boot').mkdir(parents=True)
		(base / 'boot/seed.exe').write_bytes(seed.read_bytes())
		(base / 'boot/atl_rt.obj').write_bytes((root / 'atl_rt.obj').read_bytes())
		(base / 'atl_rt.obj').write_bytes(b'app')
		files = ('boot/seed.exe', 'boot/atl_rt.obj', 'atl_rt.obj')
		data = {key: release.digest(base / key) for key in files}
		(base / 'inputs.json').write_text(json.dumps(data), encoding='utf-8')
		cc = base / 'candidate.exe'
		cc.write_bytes(name.encode())
		return cc

	first = build('stage1', root / 'AT-V2.exe')
	second = build('stage2', first)
	before['runtime'] = release.digest(second.with_name('atl_rt.obj'))
	assert verify.check_chain(first, second, before)['seed'] == release.digest(first)
	for key in ('AT-V2.exe', 'atl_rt_boot.obj', 'runtime'):
		with pytest.raises(ValueError):
			verify.check_chain(first, second, {**before, key: 'wrong'})
	first.write_bytes(b'changed')
	with pytest.raises(ValueError, match='引导种子'):
		verify.check_chain(first, second, before)
