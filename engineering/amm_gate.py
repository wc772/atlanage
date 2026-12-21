"""Serial, memory-capped AMM regression gate for a self-hosted Windows candidate."""
import argparse
from dataclasses import dataclass
import json
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile

if __package__:
	from .candidate import ROOT, MIB, digest
	from .guarded import logged
else:
	from candidate import ROOT, MIB, digest
	from guarded import logged


@dataclass(frozen=True)
class Case:
	name: str
	lines: tuple[str, ...]
	pauses: int = 0
	max_mib: int = 96
	rc: int = 0
	loops: int | None = None
	disable_auto: bool = False
	module: bool = False
	batches: int = 0

	@property
	def source(self):
		base = ROOT / 'engineering/cases/amm'
		return base / (self.name + '.at')


DENIED = {'commit_denied', 'auto_denied'}
CASES = (
	Case('automatic', ('mixed=45001950000',), max_mib=64, loops=1),
	Case('automatic', ('mixed=45001950000',), max_mib=64, loops=1, module=True),
	Case('auto_counter', ('counters=109999,70000,270003,90002,12', 'stats=110002,0'),
		 max_mib=64, loops=2, module=True),
	Case('auto_steady', ('sum=803999980000000', 'stats=40000000,0,0', 'over4GiB'),
		 max_mib=64, loops=1),
	Case('automatic_tasks', ('a=125000250000', 'b=125000750000', 'c=125001250000',
							 'd=125001750000'), loops=1),
	Case('auto_batches', ('batches=910800000,67,50010,99', 'kept=记录0,记录2', 'stats=900010,0'),
		 max_mib=64, loops=4),
	Case('auto_batches', ('batches=910800000,67,50010,99', 'kept=记录0,记录2', 'stats=0,0'),
		 max_mib=144, loops=0, disable_auto=True),
	Case('auto_edges', ('values=2110464,2000210,51330816,42', 'stats=2580,512,0', 'reused',
						'nested=2110464,2580', 'kept=2110464,2000210,51330816'), max_mib=64, loops=4),
	Case('auto_edges', ('values=2110464,2000210,51330816,42', 'stats=0,0,0',
						'nested=2110464,0', 'kept=2110464,2000210,51330816'),
		 max_mib=144, loops=0, disable_auto=True),
	Case('auto_text', ('text=100000,1xxxx', 'stats=100000,0'), max_mib=64, loops=2),
	Case('concat', ('short=416', 'long=60000,180000,中文', 'copy=前42,前42后,前42前42',
					'mixed=7号,-12,空'), max_mib=64),
	Case('concat_ctor', ('length=100000', 'for=100000,ab', 'local=前,2', 'list=甲,2',
						 'global=旧,2'), max_mib=64),
	Case('text_buffers', ('中文',), pauses=256, max_mib=64),
	Case('escape', ('caught=异常2', 'return=返回2', 'after=末尾3,全局3', 'stored=保留0,保留1,保留3',
					'capture=任务0,任务3'), loops=0),
	Case('auto_unwind', ('sum=500500', 'stats=1002,0', 'caught', 'task=500500', 'forwarded'), loops=2),
	Case('auto_denied', (), max_mib=256, rc=1, loops=1),
	Case('recycle', ('cycle=2,1,1', 'isolate=0,1,1,99', 'rounds=1,1000000,2,99',
					 'off=0,1,3,0,0'), max_mib=64, loops=0),
	Case('regions', ('enter=1,1,1', 'sum=42,42', 'reclaimed', 'extra=0'), 3),
	Case('containers', ('local=值199,99', 'old=13,42,33,9'), 2),
	Case('modes', ('region=1', 'conflict=0,0,0', 'unwind=0', 'retry=1', 'arc=1,0,0', 'gc=1,0,0')),
	Case('graph', ('before=1,2,2', 'partial=0,0', 'mid=0,0,2', 'collect=2,3,2',
				   'drain=1,1', 'alive=1,2,1', 'again=0', 'detached=2,2', 'last=0,1,0')),
	Case('capacity', ('full=4096,0,0,1', 'release=0,0,1,1', 'slice=0,1,1,4094',
					  'cascade=4095,4096,0,0', 'reuse=1,0,1,0')),
	Case('barriers', ('del=3', 'set=2,2', 'clear=1,1', 'dict=1,2', '', 'fmt=42',
					  'large=42', '[]', 'borrow=1,1', 'end=0,0,2')),
	Case('tasks', ('initial=1', 'a=3200040000', 'b=3200120000', 'c=3200200000',
				   'd=3200280000', 'main=0,0', 'pinned=42', 'capture=0', 'capture=1',
				   'capture=2', 'capture=3'), max_mib=192),
	Case('oversize', (), rc=1),
	# Windows may include the rejected request in the reported peak.
	Case('commit_denied', (), max_mib=256, rc=1),
	Case('mm_region_bench', ('总=39998000000',), 200),
	Case('arc_selftest', ('arc=127', 'retains=1', 'releases=2', 'zero=1', 'arc2=7',
						  'arc3=63', 'arc4=7', 'arc5=31', '环收集次数=1', '环已收=3',
						  '环工作量=21', '升级次数=5', '已排水=5', 'ARC_STAGE1_OK')),
	Case('arc6_auto_cycle', ('arc6=1', 'ARC6_AUTO_OK')),
)
FIELDS = ('n', 'freed', 'maxticks', *(f'h{i}' for i in range(8)), 'total', 'committed')
PAUSE = re.compile(r'\[mm-pause\] ' + ' '.join(f'{k}=(?P<{k}>[0-9]+)' for k in FIELDS))


def sustained(batches):
	if not 1 <= batches <= 4096:
		raise ValueError('sustain-batches must be in [1, 4096]')
	# Two successful iterations before each exception, one overflow, then the full batch.
	n = 100_000
	lines = []
	for offset, task in enumerate('abcd', 1):
		total = batches * (n * (n - 1) // 2 + offset * n + 100_001)
		lines.append(f'{task}=sum={total},{batches},{(n + 3) * batches},{batches},0')
	return Case('auto_sustained', tuple(lines), loops=3, batches=batches)


def validate(case, rec, stdout, stderr):
	if case.name in DENIED and rec.get('limit_mib') != 96:
		raise ValueError('commit refusal must be tested inside the 96 MiB job')
	if rec['rc'] != case.rc:
		raise ValueError(f"exit {rec['rc']:#x}, expected {case.rc}")
	if not 0 < rec['peak_mib'] <= case.max_mib:
		raise ValueError(f"peak {rec['peak_mib']} MiB outside (0, {case.max_mib}]")
	if tuple(stdout.splitlines()) != case.lines:
		raise ValueError('unexpected stdout: ' + repr(stdout[:512]))
	if not case.pauses:
		want = ['atlanage: 致命错误: out of memory'] if case.rc == 1 else []
		if stderr.splitlines() != want:
			raise ValueError('unexpected stderr: ' + repr(stderr[:256]))
		return
	m = PAUSE.fullmatch(stderr.removesuffix('\n'))
	if not m:
		raise ValueError('invalid pause report: ' + repr(stderr[:256]))
	fields = {k: int(v) for k, v in m.groupdict().items()}
	if fields['n'] != case.pauses or sum(fields[f'h{i}'] for i in range(8)) != fields['n']:
		raise ValueError('missing or duplicated pause samples')
	bounds = (3000, 30000, 300000, 3000000, 15000000, 75000000, 375000000)
	highest = max(i for i in range(8) if fields[f'h{i}'])
	if highest != sum(fields['maxticks'] >= bound for bound in bounds):
		raise ValueError('pause maximum disagrees with histogram')
	if not 0 < fields['freed'] < fields['total'] or not 0 < fields['committed'] <= 8 * MIB:
		raise ValueError('invalid byte accounting or retained region too large')
	if case.name == 'containers' and fields['total'] <= 8 * MIB:
		raise ValueError('decommit path not exercised')
	if case.name == 'mm_region_bench':
		# 4M lists, each has at least a 16B box and 80B of HDR16 + data.
		if not 384_000_000 <= fields['total'] <= 640_000_000:
			raise ValueError('unexpected cumulative allocation')
		if fields['maxticks'] >= 15_000_000 or any(fields[f'h{i}'] for i in (5, 6, 7)):
			raise ValueError('long pause in steady-state reuse')
	rec['pause'] = fields


def _text(path):
	# A runaway child must not turn log validation into an unbounded read.
	if path.stat().st_size > 65536:
		raise ValueError(f'excess output: {path}')
	return path.read_text(encoding='utf-8')


def check_assembly(case, path):
	if path.stat().st_size > 2 * MIB:
		raise ValueError('excess assembly output')
	asm = path.read_bytes()
	entry = rb'__atl_mod_[0-9a-fA-F]+' if case.module else rb'__atl_main'
	if not re.search(rb'(?m)^' + entry + rb':\r?$', asm):
		raise ValueError('missing assembly listing')
	counts = {op: 0 for op in ('open', 'reset', 'close')}
	for match in re.finditer(rb'(?m)^[ \t]*call[ \t]+rt_mm_auto_(open|reset|close)\b', asm):
		counts[match[1].decode('ascii')] += 1
	if any(n != case.loops for n in counts.values()):
		raise ValueError(f'expected {case.loops} automatic loops, got {counts}')
	return counts


def exercise(cc, case, folder, row, *, pro=False, repeat=1):
	"""Use the same memory limits and assertions on the unpacked application toolchain."""
	folder.mkdir()
	env = dict(os.environ, ATL_GC='0', TEMP=str(folder), TMP=str(folder), TMPDIR=str(folder))
	env.pop('ATL_POOL_REGION_MB', None)
	product = 'app.obj' if case.module else 'app.exe'
	argv = [cc, '-c' if case.module else '-exe', case.source, '-out=' + product]
	if pro:
		argv.append('-pro')
	if case.loops is not None:
		argv.append('-dumpasm')
	if case.disable_auto:
		argv.append('-no-amm')
	row['build'] = logged(folder, 'build', argv, limit_mib=384, timeout=30, env=env)
	if row['build']['rc'] or not (folder / product).is_file():
		raise ValueError('compile failed; see build.err')
	if case.loops is not None:
		row['assembly'] = check_assembly(case, folder / 'build.out')
	if case.module:
		if not (folder / 'app.obj.atmeta').is_file():
			raise ValueError('missing module metadata')
		row['link'] = logged(folder, 'link', [cc, '-link', product, '-out=app.exe'],
							 limit_mib=384, timeout=30, env=env)
		if row['link']['rc'] or not (folder / 'app.exe').is_file():
			raise ValueError('link failed; see link.err')
	limit = 96 if case.name in DENIED else case.max_mib + 64
	trials = repeat if case.name in {'automatic_tasks', 'auto_unwind', 'tasks'} else 1
	command = [folder / 'app.exe']
	if case.batches:
		command.append(str(case.batches))
		row['batches_per_task'] = case.batches
	row['runs'] = []
	for i in range(trials):
		stem = 'run' if not i else f'run-{i + 1}'
		rec = logged(folder, stem, command, limit_mib=limit, timeout=max(20, case.batches), env=env)
		row['runs'].append(rec)
		row['run'] = max(row['runs'], key=lambda r: r['peak_mib'])
		validate(case, rec, _text(folder / (stem + '.out')), _text(folder / (stem + '.err')))
	row['ok'] = True


def check_atomic_alignment(runtime):
	"""AT 链接器按 16 字节合并各模块的 .bss，64 位原子量的节内偏移须为 8 的倍数。"""
	required = {b'rt_gc_bump', b'rt_gc_in_at', b'rt_gc_alloc_lock', b'rt_gc_big_lock',
				b'rt_gc_collect_lock', b'rt_tlab_taken', b'rt_gc_aux_head'}
	data = runtime.read_bytes()
	table, count = struct.unpack_from('<II', data, 8)
	strings = table + count * 18
	if not table or strings + 4 > len(data):
		raise ValueError('invalid runtime COFF symbol table')
	pos = table
	while pos < strings:
		name, offset, section, _, _, aux = struct.unpack_from('<8sIhHBB', data, pos)
		pos += 18 * (1 + aux)
		if name[:4] == b'\0' * 4:
			start = strings + int.from_bytes(name[4:], 'little')
			name = data[start:data.index(b'\0', start)]
		else:
			name = name.rstrip(b'\0')
		if name in required:
			if section <= 0 or offset % 8:
				raise ValueError(f'{name.decode()}: unaligned atomic at offset {offset:#x}')
			required.remove(name)
	if required:
		raise ValueError(f'missing runtime atomics: {sorted(required)}')


def gate(cc, parent, repeat=1, sustain_batches=None):
	if not 1 <= repeat <= 100:
		raise ValueError('repeat must be in [1, 100]')
	cases = CASES if sustain_batches is None else (sustained(sustain_batches),)
	cc = cc.resolve(strict=True)
	runtime = cc.with_name('atl_rt.obj')
	check_atomic_alignment(runtime)
	parent = parent.resolve()
	if parent.is_relative_to(ROOT):
		raise ValueError('--out must be outside the workspace')
	parent.mkdir(parents=True, exist_ok=True)
	work = Path(tempfile.mkdtemp(prefix='at-amm-', dir=parent))
	print(work, flush=True)
	report = dict(compiler=digest(cc), runtime=digest(runtime), cases=[], ok=False,
				  suite='standard' if sustain_batches is None else 'sustained')
	log = work / 'summary.json'
	for case in cases:
		for pro in (False, True):
			label = case.name + ('-module' if case.module else '')
			label += ('-pro' if pro else '') + ('-no-amm' if case.disable_auto else '')
			folder = work / label
			row = dict(name=label, ok=False)
			report['cases'].append(row)
			try:
				exercise(cc, case, folder, row, pro=pro, repeat=repeat)
			except (ValueError, subprocess.TimeoutExpired) as exc:
				row['error'] = str(exc)
			finally:
				log.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
			print(label, 'PASS' if row['ok'] else 'FAIL', row.get('run', {}).get('peak_mib'),
				  row.get('error', ''), flush=True)
	if digest(cc) != report['compiler'] or digest(runtime) != report['runtime']:
		raise ValueError('candidate changed while running AMM gate')
	report['ok'] = all(row['ok'] for row in report['cases'])
	log.write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
	return report['ok']


if __name__ == '__main__':
	cli = argparse.ArgumentParser(description=__doc__)
	cli.add_argument('--cc', type=Path, required=True)
	cli.add_argument('--out', type=Path, default=Path(tempfile.gettempdir()))
	cli.add_argument('--repeat', type=int, default=1, help='串行复测并发和异常场景的次数（1..100）')
	cli.add_argument('--sustain-batches', type=int,
					 help='仅跑同进程四任务连续负载，每任务批数（1..4096）；不替代普通门禁')
	options = cli.parse_args()
	if options.sustain_batches is not None and options.repeat != 1:
		cli.error('--sustain-batches 与重复启动进程的 --repeat 不能并用')
	raise SystemExit(0 if gate(options.cc, options.out, options.repeat, options.sustain_batches) else 1)
