"""Negative controls for the AMM gate and the process-tree guard."""
import subprocess
import sys

import pytest

from engineering import amm_gate, guarded


BENCH = next(case for case in amm_gate.CASES if case.name == 'mm_region_bench')
OUT = '总=39998000000\n'
REPORT = ('[mm-pause] n=200 freed=127994208 maxticks=700 '
		  'h0=200 h1=0 h2=0 h3=0 h4=0 h5=0 h6=0 h7=0 total=447994208 committed=3145728\n')


def test_require_complete_reuse_evidence():
	rec = dict(rc=0, peak_mib=40)
	amm_gate.validate(BENCH, rec, OUT, REPORT)
	assert rec['pause']['n'] == 200
	for bad in ('', REPORT * 2, REPORT.replace('n=200', 'n=199'),
				REPORT.replace('h0=200', 'h0=199'), REPORT.replace('447994208', '127994208'),
				REPORT.replace('3145728', '16777216'), REPORT.replace('700', '15000000')):
		with pytest.raises(ValueError):
			amm_gate.validate(BENCH, rec, OUT, bad)
	for bad in (dict(rc=1, peak_mib=40), dict(rc=0, peak_mib=340), dict(rc=0, peak_mib=0)):
		with pytest.raises(ValueError):
			amm_gate.validate(BENCH, bad, OUT, REPORT)
	with pytest.raises(ValueError):
		amm_gate.validate(BENCH, rec, OUT + 'error\n', REPORT)


def test_no_crash_or_silent_success_for_oversize():
	case = next(case for case in amm_gate.CASES if case.name == 'oversize')
	msg = 'atlanage: 致命错误: out of memory\n'
	amm_gate.validate(case, dict(rc=1, peak_mib=36), '', msg)
	for code, err in ((0, ''), (1, ''), (0xc0000005, msg)):
		with pytest.raises(ValueError):
			amm_gate.validate(case, dict(rc=code, peak_mib=36), '', err)


def test_sustained_checks_each_worker_and_recovery():
	for n in (-1, 0, 4097):
		with pytest.raises(ValueError):
			amm_gate.sustained(n)
	case = amm_gate.sustained(2)
	assert case.loops == 3 and case.batches == 2
	assert case.lines[0] == 'a=sum=10000300002,2,200006,2,0'
	assert case.lines[3] == 'd=sum=10000900002,2,200006,2,0'
	out = '\n'.join(case.lines)
	amm_gate.validate(case, dict(rc=0, peak_mib=60), out, '')
	for bad in (out.replace('200006', '200005'), out.replace(',2,0', ',2,1'), out.split('\nd=')[0]):
		with pytest.raises(ValueError):
			amm_gate.validate(case, dict(rc=0, peak_mib=60), bad, '')


@pytest.mark.parametrize('name', ['commit_denied', 'auto_denied'])
def test_refusal_requires_a_real_limited_job(name):
	case = next(case for case in amm_gate.CASES if case.name == name)
	err = 'atlanage: 致命错误: out of memory\n'
	amm_gate.validate(case, dict(rc=1, peak_mib=160, limit_mib=96), '', err)
	for limit in (None, 95, 256):
		with pytest.raises(ValueError, match='96 MiB'):
			amm_gate.validate(case, dict(rc=1, peak_mib=160, limit_mib=limit), '', err)


def test_automatic_loop_requires_all_three_calls_and_rejects_escape(tmp_path):
	auto = next(case for case in amm_gate.CASES if case.name == 'automatic')
	escape = next(case for case in amm_gate.CASES if case.name == 'escape')
	path = tmp_path / 'build.out'
	header = b'__atl_main:\nextern rt_mm_auto_open\n; call rt_mm_auto_close\n'
	calls = [f'    call rt_mm_auto_{op}\n'.encode() for op in ('open', 'reset', 'close')]
	path.write_bytes(header)
	assert not any(amm_gate.check_assembly(escape, path).values())
	for body in (b'', *calls, b''.join(calls) * 2, b''.join(calls[:2]), b''.join(calls[1:])):
		path.write_bytes(header + body)
		with pytest.raises(ValueError, match='automatic loops'):
			amm_gate.check_assembly(auto, path)
	path.write_bytes(header + b''.join(calls))
	assert amm_gate.check_assembly(auto, path) == dict(open=1, reset=1, close=1)
	module = next(case for case in amm_gate.CASES if case.module)
	with pytest.raises(ValueError, match='missing'):
		amm_gate.check_assembly(module, path)
	with pytest.raises(ValueError, match='automatic loops'):
		amm_gate.check_assembly(escape, path)
	path.write_bytes(b'__atl_mod_ABCDEF01:\r\n' + b''.join(calls))
	assert amm_gate.check_assembly(module, path) == dict(open=1, reset=1, close=1)
	path.write_bytes(b'')
	with pytest.raises(ValueError, match='missing'):
		amm_gate.check_assembly(escape, path)


@pytest.mark.parametrize('name', ['auto_edges', 'auto_batches'])
def test_auto_and_fallback_same_result_different_ownership(name):
	auto, fallback = [case for case in amm_gate.CASES if case.name == name]
	def values(case):
		return [line for line in case.lines if line.startswith(('values=', 'batches=', 'kept='))]
	assert len(values(auto)) == 2 and values(auto) == values(fallback)
	assert fallback.disable_auto and not auto.disable_auto
	assert auto.loops == 4 and fallback.loops == 0
	with pytest.raises(ValueError, match='stdout'):
		amm_gate.validate(auto, dict(rc=0, peak_mib=34), '\n'.join(fallback.lines), '')
	with pytest.raises(ValueError, match='peak'):
		amm_gate.validate(auto, dict(rc=0, peak_mib=107), '\n'.join(auto.lines), '')


def test_guard_refuses_unsafe_limits():
	for limit, timeout in ((0, 1), (-1, 1), (32, 0)):
		with pytest.raises(ValueError):
			guarded.run(['never-started.exe'], limit_mib=limit, timeout=timeout)


def test_nested_limit_cannot_raise_parent_budget(monkeypatch):
	monkeypatch.setenv('AT_ENGINEERING_JOB_MIB', '512')
	assert guarded.effective_limit(8192) == 512
	assert guarded.effective_limit(96) == 96
	monkeypatch.setenv('AT_ENGINEERING_JOB_MIB', '0')
	with pytest.raises(ValueError):
		guarded.run(['never-started.exe'], limit_mib=96, timeout=1)


@pytest.mark.parametrize('available,headroom', [(4095, 8192), (8192, 4095), (4500, 8192), (8192, 4500)])
def test_guard_does_not_start_without_both_reserves(monkeypatch, available, headroom):
	class Kernel:
		def GlobalMemoryStatusEx(self, ptr):
			ptr._obj.available = available * guarded.MIB
			ptr._obj.headroom = headroom * guarded.MIB
			return 1

	monkeypatch.setattr(guarded, '_kernel', Kernel)
	with pytest.raises(MemoryError):
		guarded.run(['never-started.exe'], limit_mib=512, timeout=1)
	if min(available, headroom) < 4096:
		with pytest.raises(MemoryError):
			guarded._headroom(Kernel())
	else:
		guarded._headroom(Kernel())


@pytest.mark.skipif(sys.platform != 'win32', reason='requires Windows job objects')
def test_guard_blocks_commit_before_pages_are_touched():
	# No actual large allocation or memory pressure: ask the OS for untouched
	# committed pages slightly above the job cap. Only the OS refusal is success.
	code = """import ctypes as c
k = c.WinDLL('kernel32', use_last_error=True)
k.VirtualAlloc.restype = c.c_void_p
p = k.VirtualAlloc(None, 112 << 20, 0x3000, 4)
raise SystemExit(0 if not p and c.get_last_error() in (8, 1455) else 1)
"""
	rec = guarded.run([sys.executable, '-B', '-c', code], limit_mib=96, timeout=10)
	assert rec['rc'] == 0
	# Windows can count even a refused commit in the high-water counter.
	# The failed VirtualAlloc and its error code above are authoritative.
	assert 0 < rec['peak_mib'] <= rec['tree_mib']


@pytest.mark.skipif(sys.platform != 'win32', reason='requires Windows job objects')
def test_guard_propagates_exit_and_timeout():
	cmd = [sys.executable, '-B', '-c']
	code = "import os; assert os.environ['AT_ENGINEERING_JOB_MIB'] == '96'; raise SystemExit(7)"
	rec = guarded.run([*cmd, code], limit_mib=96, timeout=10)
	assert rec['rc'] == 7
	with pytest.raises(subprocess.TimeoutExpired):
		guarded.run([*cmd, 'import time; time.sleep(10)'], limit_mib=96, timeout=0.5)
