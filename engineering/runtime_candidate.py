"""Build the application runtime in a fresh directory. Never replace a seed."""
import argparse
import json
import shutil
import sys
import tempfile
from pathlib import Path

if __package__:
	from .candidate import ROOT, digest, project, require, run
else:
	from candidate import ROOT, digest, project, require, run


def build_runtime(seed, parent):
	parent = parent.resolve()
	parent.mkdir(parents=True, exist_ok=True)
	work = Path(tempfile.mkdtemp(prefix='runtime-', dir=parent))
	print(work, flush=True)
	sources = ('atl_rt.at', 'atl_atg_runtime.at', 'atl_proc_runtime.at')
	normalizers = ('_strip_tmp.py', '_rt_fix.py')
	inputs = {name: ROOT / 'self-hosted' / name for name in sources}
	inputs.update({name: ROOT / name for name in normalizers})
	inputs['seed.exe'] = seed.resolve(strict=True)
	for name, original in inputs.items():
		shutil.copy2(original, work / name)
	manifest = {name: digest(work / name) for name in inputs}
	(work / 'inputs.json').write_text(json.dumps(manifest, indent=2), encoding='utf-8')
	cc = work / 'seed.exe'
	raw = run(work, 'rt-compile', [cc, '-time', sources[0]], out=work / 'raw.asm', large=True)
	require(raw, project.MIN_RT_ASM)
	with raw.open('rb') as f:
		if b'v1.0 generated assembly' not in f.read(80):
			raise RuntimeError('unexpected runtime assembly generator')
	# Use the same normalizers and symbol checks as atcli_helpers/_atcli_step.py.
	asm = work / '_atl_build.asm'
	shutil.copyfile(raw, asm)
	for name in normalizers:
		run(work, Path(name).stem, [sys.executable, '-B', name], timeout=60)
	require(asm, project.MIN_RT_ASM)
	normalized = asm.read_bytes()
	if b'global __atl_gc_roots' in normalized or b'global __atl_func_' in normalized:
		raise RuntimeError('runtime still shadows application symbols')
	if b'global atl_exc_push' not in normalized:
		raise RuntimeError('missing task exception ABI')
	run(work, 'rt-assemble', [cc, '-time', '-obj', asm.name, '-out=atl_rt.obj'], large=True)
	obj = work / 'atl_rt.obj'
	require(obj, project.MIN_RT_OBJ)
	for name, original in inputs.items():
		if digest(original) != manifest[name]:
			raise RuntimeError(f'input changed during runtime build: {name}')
	print('runtime:', obj, digest(obj), flush=True)
	return obj


if __name__ == '__main__':
	cli = argparse.ArgumentParser(description=__doc__)
	cli.add_argument('--seed', type=Path, default=ROOT / 'AT-V2.exe')
	cli.add_argument('--out', type=Path, default=ROOT / '.atcache' / 'engineering')
	options = cli.parse_args()
	build_runtime(options.seed, options.out)
