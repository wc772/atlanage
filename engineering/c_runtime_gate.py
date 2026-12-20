"""Build a fresh Windows C runtime and check it without linking atl_rt.obj.

The C parser handles the synchronous and OS-thread examples. For asynchronous syntax the
self-hosted frontend is used, followed by NASM, GCC and the same C runtime.
Every step runs outside the repository, even C --asm with its fixed filename.
"""
from __future__ import annotations

import argparse
import json
from pathlib import Path
import re
import subprocess
import sys
import tempfile

if __package__:
	from . import runtime_suite as suite
else:
	import runtime_suite as suite
sys.path.insert(0, str(suite.REPO))
from run_tests_native import expected_lines

C = suite.REPO / 'c-atlanage'
RT = C / 'runtime'
INCLUDES = ['-I', C, '-I', RT]
LIBS = ['-lkernel32', '-luser32', '-lwininet', '-lws2_32', '-lshell32', '-lgdi32', '-lwinmm']
C_CASES = (
	suite.RunCase('c_thread_frames', 'case_c_thread_frames.at', ('start:A/err:A', 'start:B/err:B')),
	suite.RunCase('c_counter_abi', 'case_c_counter_abi.at', ('SUM=66',)),
	suite.RunCase('c_counter_normal', 'case_c_counter_abi.at', ('SUM=66',)),
	suite.RunCase('c_gc_promoted', 'case_c_gc_promoted.at', ('NUM=42', 'STR=value:41')),
	suite.RunCase('c_gc_concurrent', 'case_c_gc_concurrent.at', ('sent:256', 'checked:256', 'checked:256')),
	suite.RunCase('c_gc_auto', 'case_c_gc_auto.at', ('A=9', 'B=9')),
	suite.RunCase('c_task_format', 'case_c_task_format.at', ('A=4096', 'B=4096')),
)
GC_MINIMUM = {
	'c_thread_frames': ('threads', 1, 0),
	'c_gc_promoted': ('promoted', 4, 2),
	'c_gc_concurrent': ('concurrent', 35, 32),
	'c_gc_auto': ('auto', 2, 0),
}


def check_gc(case_id, stderr):
	# Require completed collections, not just calls that may have been optimized away.
	tag, full, young = GC_MINIMUM[case_id]
	lines = [line for line in stderr.splitlines() if line.strip()]
	report = re.fullmatch(r'\[mem:(\w+)\] gc=(\d+)\(full=(\d+),young=(\d+)\)'
						  r'(?: \w+=\d+(?:MB|\(\d+B\))?)*', lines[0]) if len(lines) == 1 else None
	if not report or report[1] != tag:
		raise ValueError(f'{case_id}: expected one GC report, got {stderr[:300]!r}')
	total, major, minor = map(int, report.groups()[1:])
	if total != major + minor or major < full or minor < young:
		raise ValueError(f'{case_id}: insufficient or inconsistent GC counts: {report.groups()}')
	return major, minor


def check_stderr(case_id, stderr):
	if case_id in GC_MINIMUM:
		return check_gc(case_id, stderr)
	if stderr:
		raise ValueError(f'{case_id}: unexpected stderr: {stderr[:300]!r}')


def check_counter_asm(case_id, text):
	calls = re.findall(r'^\s*call (__atl_func_\d+(?:__fast)?)\b', text, re.M)
	if len(calls) != 1 or calls[0].endswith('__fast') != (case_id == 'c_counter_abi'):
		raise ValueError(f'{case_id}: wrong call path: {calls}')
	parts = re.split(rf'^{re.escape(calls[0])}:$', text, flags=re.M)
	if len(parts) != 2:
		raise ValueError(f'{case_id}: missing or duplicate label for {calls[0]}')
	body = re.split(r'^global ', parts[1], maxsplit=1, flags=re.M)[0]
	head, ret, _ = body.partition('\n    ret')
	if not ret or not re.search(r'mov r12, \[rbp [^\]]+\]\s*; load counter', head):
		raise ValueError(f'{case_id}: missing register counter or return in {calls[0]}')


def command(work, label, argv, *, stdout=None, timeout=90, rc=0):
	log = work / (label + '.err')
	output = stdout or work / (label + '.out')
	with (work / 'commands.jsonl').open('a', encoding='utf-8') as trace:
		trace.write(json.dumps(list(map(str, argv)), ensure_ascii=False) + '\n')
	with output.open('xb') as out, log.open('xb') as err:
		p = subprocess.run(argv, cwd=work, stdin=subprocess.DEVNULL, stdout=out, stderr=err, timeout=timeout)
	if p.returncode != rc:
		raise RuntimeError(f'{label}: rc={p.returncode}, expected={rc}; see {log}')
	return output


def build(work):
	objects = []
	for name in ('runtime', 'atl_lib', 'atl_data', 'common', 'gc', 'atl_ui'):
		obj = work / (name + '.o')
		command(work, name, ['gcc', '-O1', '-ffreestanding', '-fno-stack-protector', *INCLUDES,
							 '-c', RT / (name + '.c'), '-o', obj])
		objects.append(obj)
	for name in ('atl_entry', 'atl_ctx'):
		obj = work / (name + '.o')
		# NASM may not decode the absolute path to a checkout with a non-ASCII name.
		asm = name + '.asm'
		(work / asm).write_bytes((RT / asm).read_bytes())
		command(work, name, ['nasm', '-f', 'win64', asm, '-o', obj.name])
		objects.append(obj)
	sources = [C / (name + '.c') for name in ('main', 'lexer', 'parser', 'ast', 'semantic', 'codegen')]
	command(work, 'frontend', ['gcc', '-O1', *INCLUDES, *sources, 'common.o', 'atl_lib.o',
							 '-o', 'frontend.exe', '-lshell32', '-lkernel32'])
	command(work, 'build-ctx', ['gcc', '-O0', C / 'rt_ctx_selftest.c', 'atl_ctx.o', '-o', 'ctx.exe', '-lkernel32'])
	command(work, 'build-gc', ['gcc', '-O2', RT / 'gc.c', RT / 'gc_selftest.c', '-o', 'gc.exe'])
	for name in ('ctx', 'gc'):
		command(work, 'run-' + name, [work / (name + '.exe')])
		print(name, 'PASS', flush=True)
	return objects


def check(work, objects, cc, case, repeat):
	folder = work / case.id
	folder.mkdir()
	if case.id in ('sync', 'try_exit', 'c_thread_frames', 'c_counter_abi', 'c_counter_normal'):
		asm = folder / '_atl_build.asm'
		opts = ['-nofastfn'] if case.id == 'c_counter_normal' else []
		command(folder, 'compile', [work / 'frontend.exe', '--asm', suite.CASES_DIR / case.entry, *opts])
		if case.id.startswith('c_counter_'):
			check_counter_asm(case.id, asm.read_text(encoding='utf-8'))
	else:
		asm = folder / 'test.asm'
		command(folder, 'compile', [cc, suite.CASES_DIR / case.entry], stdout=asm)
	command(folder, 'assemble', ['nasm', '-f', 'win64', asm.name, '-o', 'test.o'])
	command(folder, 'link', ['gcc', '-nostdlib', '-nodefaultlibs', '-nostartfiles', '-o', 'test.exe',
							 'test.o', *objects, *LIBS])
	collections = []
	for i in range(repeat):
		result = command(folder, f'run-{i}', [folder / 'test.exe'], timeout=15, rc=case.expect_exit)
		lines = result.read_text(encoding='utf-8').splitlines()
		if lines != list(case.expect):
			raise RuntimeError(f'{case.id} run {i}: expected {case.expect}, got {lines[:20]}')
		counts = check_stderr(case.id, result.with_suffix('.err').read_text(encoding='utf-8'))
		if counts:
			collections.append(counts)
	if collections:
		return dict(full=sum(pair[0] for pair in collections), young=sum(pair[1] for pair in collections))


def main():
	cli = argparse.ArgumentParser(description=__doc__)
	cli.add_argument('--cc', type=Path, required=True)
	cli.add_argument('--repeat', type=int, default=1)
	args = cli.parse_args()
	cc = args.cc.resolve(strict=True)
	if args.repeat <1 or Path(tempfile.gettempdir()).resolve().is_relative_to(suite.REPO):
		cli.error('need a positive repeat count and a TEMP directory outside the repository')
	work = Path(tempfile.mkdtemp(prefix='at-c-runtime-'))
	print(work, flush=True)
	objects = build(work)
	path = suite.REPO / '测试' / '55_异常处理.at'
	lines = tuple(expected_lines(str(path)))
	if not lines:
		raise ValueError('empty synchronous test contract')
	sync = suite.RunCase('sync', str(path), lines)
	report = {}
	for case in (sync, *suite.RUN_CASES, *C_CASES):
		repeat = 1 if case == sync else args.repeat
		try:
			counts = check(work, objects, cc, case, repeat)
			report[case.id] = dict(ok=True, passed=repeat)
			if counts:
				report[case.id]['collections'] = counts
			print(case.id, 'PASS', repeat, flush=True)
		except (OSError, subprocess.TimeoutExpired, ValueError, RuntimeError) as exc:
			report[case.id] = dict(ok=False, error=str(exc))
			print(case.id, 'FAIL', exc, flush=True)
		(work / 'cases.json').write_text(json.dumps(report, ensure_ascii=False, indent=2), encoding='utf-8')
	return int(not all(r['ok'] for r in report.values()))


if __name__ == '__main__':
	sys.exit(main())
