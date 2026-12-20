"""Build an isolated self-host candidate. This command never installs it.

python engineering/candidate.py [--seed path] [--converge]
Each run snapshots compiler sources and saves timings, hashes and stderr.
The compiler's own runtime and the one it links into apps are separate.
"""
import argparse
import ctypes
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
import atcli_project as project
from atcli_trim import _open_process

MIB = 1 << 20


def digest(path):
	with path.open('rb') as f:
		return hashlib.file_digest(f, 'sha256').hexdigest()


class Memory(ctypes.Structure):
	_fields_ = [('size', ctypes.c_uint32), ('faults', ctypes.c_uint32)] + [
		(name, ctypes.c_size_t) for name in ('peak_ws', 'ws', 'peak_pg', 'pg',
		'peak_np', 'np', 'commit', 'peak_commit', 'private')]


class SystemMemory(ctypes.Structure):
	_fields_ = [('size', ctypes.c_uint32), ('load', ctypes.c_uint32)] + [
		(name, ctypes.c_uint64) for name in ('total', 'available', 'limit',
		'headroom', 'virtual', 'free_virtual', 'extended')]


def monitor(proc, record, timeout, large):
	kernel = ctypes.WinDLL('kernel32', use_last_error=True)
	ps = ctypes.WinDLL('psapi', use_last_error=True)
	ps.GetProcessMemoryInfo.argtypes = [ctypes.c_void_p, ctypes.POINTER(Memory), ctypes.c_uint32]
	ps.EmptyWorkingSet.argtypes = [ctypes.c_void_p]
	kernel.CloseHandle.argtypes = [ctypes.c_void_p]
	mem = Memory(ctypes.sizeof(Memory))
	system = SystemMemory(ctypes.sizeof(SystemMemory))
	deadline = time.monotonic() + timeout
	handle = _open_process(proc.pid)
	if not handle:
		if proc.poll() is not None:
			return
		raise ctypes.WinError(ctypes.get_last_error())
	try:
		while proc.poll() is None:
			if time.monotonic() > deadline:
				raise TimeoutError(record['stage'])
			if not ps.GetProcessMemoryInfo(handle, ctypes.byref(mem), mem.size):
				if proc.poll() is not None:
					break
				raise ctypes.WinError(ctypes.get_last_error())
			record['peak_ws_mib'] = round(mem.peak_ws / MIB,1)
			record['peak_commit_mib'] = round(mem.peak_commit / MIB,1)
			if not kernel.GlobalMemoryStatusEx(ctypes.byref(system)):
				raise ctypes.WinError(ctypes.get_last_error())
			if system.headroom <4096 * MIB or system.available <2048 * MIB:
				raise MemoryError('stopping before exhausting system memory')
			if mem.private > (45056 if large else 2048) * MIB:
				raise MemoryError('process private memory limit')
			if mem.ws >6144 * MIB and large and ps.EmptyWorkingSet(handle):
				record['trims'] +=1
			try:
				proc.wait(timeout=0.12)
			except subprocess.TimeoutExpired:
				pass
	finally:
		kernel.CloseHandle(handle)


def run(folder, label, args, *, out=None, timeout=1200, large=False):
	err = folder / (label + '.err')
	out = out or folder / (label + '.out')
	start = time.monotonic()
	record = dict(stage=label, trims=0)
	print('start', label, flush=True)
	env = os.environ.copy()
	if large:
		env.setdefault('ATL_GC', '0')
	with out.open('xb') as fo, err.open('xb') as fe:
		with subprocess.Popen(args, cwd=folder, stdout=fo, stderr=fe, env=env,
							 stdin=subprocess.DEVNULL) as proc:
			try:
				monitor(proc, record, timeout, large)
			finally:
				if proc.poll() is None:
					proc.kill()
					proc.wait()
				record.update(seconds=round(time.monotonic() - start,3), rc=proc.returncode)
				with (folder / 'timings.jsonl').open('a', encoding='utf-8') as f:
					print(json.dumps(record), file=f)
				print(record, flush=True)
	if proc.returncode:
		tail = err.read_text(encoding='utf-8', errors='replace')[-1800:]
		raise RuntimeError(f'{label}: {proc.returncode} {tail}')
	return out


def require(path, minimum):
	if not path.is_file() or path.stat().st_size < minimum:
		raise RuntimeError(f'missing or truncated: {path}')


def build(args):
	parent = args.out.resolve()
	parent.mkdir(parents=True, exist_ok=True)
	folder = Path(tempfile.mkdtemp(prefix='candidate-', dir=parent))
	print(folder, flush=True)
	inputs = {rel: ROOT / rel for rel in project.cc_inputs() if rel != project.SEED}
	inputs.update({'boot/seed.exe': args.seed.resolve(), 'boot/atl_rt.obj': args.boot.resolve(),
				 'atl_rt.obj': args.runtime.resolve()})
	manifest = {}
	for rel, path in inputs.items():
		target = (folder / rel).resolve()
		if not target.is_relative_to(folder):
			raise ValueError(f'nonlocal input: {rel}')
		target.parent.mkdir(exist_ok=True, parents=True)
		shutil.copy2(path, target)
		manifest[rel] = digest(target)
	(folder / 'inputs.json').write_text(json.dumps(manifest, indent=2), encoding='utf-8')
	seed = folder / 'boot' / 'seed.exe'
	entry = project.CC_ENTRY
	asm = folder / 'cc.asm'
	obj = folder / 'cc.obj'
	cc = folder / 'candidate.exe'
	run(folder, 'compile', [seed, '-time', entry], out=asm, large=True)
	require(asm, project.MIN_CC_ASM)
	run(folder, 'assemble', [seed, '-time', '-obj', asm.name, '-out=' + obj.name], large=True)
	require(obj, project.MIN_CC_OBJ)
	run(folder, 'link', [seed, '-time', '-link', obj.name, '-out=' + cc.name], large=True)
	require(cc, project.MIN_CC_EXE)
	(folder / 'smoke.at').write_text('打印(6 *7);\n', encoding='utf-8')
	run(folder, 'smoke-build', [cc, '-exe', 'smoke.at', '-out=smoke.exe'], timeout=30)
	smoke = run(folder, 'smoke-run', [folder / 'smoke.exe'], timeout=10)
	if smoke.read_bytes().splitlines() != [b'42']:
		raise RuntimeError('incorrect smoke output')
	print('candidate:', cc, digest(cc), flush=True)
	if args.converge:
		again = run(folder, 'converge', [cc, '-time', entry], out=folder / 'next.asm', large=True)
		require(again, project.MIN_CC_ASM)
		if digest(again) != digest(asm):
			raise RuntimeError('adjacent generations differ; not a fixed point')
		print('assembly fixed point:', digest(again), flush=True)
		# Re-assemble and link with the *candidate*, not the seed. The next
		# compiler needs the boot runtime rather than the app runtime.
		boot_cc = folder / 'boot' / 'stage2.exe'
		shutil.copy2(cc, boot_cc)
		run(folder, 'reassemble', [boot_cc, '-time', '-obj', again.name, '-out=next.obj'], large=True)
		if digest(folder / 'next.obj') != digest(obj):
			raise RuntimeError('object fixed point failed')
		run(folder, 'relink', [boot_cc, '-time', '-link', 'next.obj', '-out=next.exe'], large=True)
		if digest(folder / 'next.exe') != digest(cc):
			raise RuntimeError('binary fixed point failed')
		print('binary fixed point:', digest(cc), flush=True)
	for name, path in inputs.items():
		if digest(path) != manifest[name]:
			raise RuntimeError(f'changed during build: {path}')
	return cc


if __name__ == '__main__':
	cli = argparse.ArgumentParser(description=__doc__)
	cli.add_argument('--seed', type=Path, default=ROOT / 'AT-V2.exe')
	cli.add_argument('--boot', type=Path, default=ROOT / 'atl_rt_boot.obj')
	cli.add_argument('--runtime', type=Path, default=ROOT / 'atl_rt.obj')
	cli.add_argument('--out', type=Path, default=ROOT / '.atcache' / 'engineering')
	cli.add_argument('--converge', action='store_true')
	build(cli.parse_args())
