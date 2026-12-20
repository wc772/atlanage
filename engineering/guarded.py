"""Run a Windows build or test under a hard process-tree commit limit."""
import argparse
import ctypes as c
from ctypes import wintypes as w
import os
from pathlib import Path
import subprocess
import sys
import time

if __package__:
	from .candidate import MIB, SystemMemory
else:
	from candidate import MIB, SystemMemory


class BasicLimits(c.Structure):
	_fields_ = [
		('process_time', c.c_int64), ('job_time', c.c_int64), ('flags', w.DWORD),
		('min_ws', c.c_size_t), ('max_ws', c.c_size_t), ('active', w.DWORD),
		('affinity', c.c_size_t), ('priority', w.DWORD), ('scheduling', w.DWORD)]


class JobLimits(c.Structure):
	_fields_ = [
		('basic', BasicLimits), ('io_counters', c.c_uint64 * 6),
		('process_limit', c.c_size_t), ('job_limit', c.c_size_t),
		('peak_process', c.c_size_t), ('peak_job', c.c_size_t)]


def _kernel():
	k = c.WinDLL('kernel32', use_last_error=True)
	k.CreateJobObjectW.argtypes = [c.c_void_p, w.LPCWSTR]
	k.CreateJobObjectW.restype = w.HANDLE
	k.SetInformationJobObject.argtypes = [w.HANDLE, c.c_int, c.POINTER(JobLimits), w.DWORD]
	k.QueryInformationJobObject.argtypes = [*k.SetInformationJobObject.argtypes, c.c_void_p]
	k.AssignProcessToJobObject.argtypes = [w.HANDLE, w.HANDLE]
	k.CloseHandle.argtypes = [w.HANDLE]
	k.GlobalMemoryStatusEx.argtypes = [c.POINTER(SystemMemory)]
	return k


def _check(ok):
	if not ok:
		raise c.WinError(c.get_last_error())


def _headroom(k, additional=0):
	m = SystemMemory(c.sizeof(SystemMemory))
	_check(k.GlobalMemoryStatusEx(c.byref(m)))
	if min(m.available, m.headroom) < (4096 + additional) * MIB:
		raise MemoryError('insufficient system memory: reserve at least 4096 MiB')


def effective_limit(limit_mib):
	"""A nested job cannot override the outer process-tree limit."""
	return min(limit_mib, int(os.environ.get('AT_ENGINEERING_JOB_MIB', limit_mib)))


def run(argv, *, limit_mib, timeout, cwd=None, stdout=None, stderr=None, env=None):
	"""Fail closed. Start the workload only after the waiting launcher is in the job."""
	limit_mib = effective_limit(limit_mib)
	if limit_mib <= 0 or timeout <= 0:
		raise ValueError('memory limit and timeout must be positive')
	env = dict(os.environ if env is None else env, AT_ENGINEERING_JOB_MIB=str(limit_mib))
	k = _kernel()
	_headroom(k, limit_mib)
	job = k.CreateJobObjectW(None, None)
	_check(job)
	start = time.monotonic()
	try:
		limits = JobLimits()
		limits.basic.flags = 0x200 | 0x2000  # JOB_MEMORY | KILL_ON_JOB_CLOSE
		limits.job_limit = limit_mib * MIB
		_check(k.SetInformationJobObject(job, 9, c.byref(limits), c.sizeof(limits)))
		launcher = [sys.executable, '-B', str(Path(__file__).resolve()), '--child', *map(str, argv)]
		with subprocess.Popen(launcher, cwd=cwd, stdin=subprocess.PIPE, stdout=stdout,
							  stderr=stderr, env=env) as proc:
			try:
				_check(k.AssignProcessToJobObject(job, int(proc._handle)))
				proc.stdin.write(b'1')
				proc.stdin.close()
				while proc.poll() is None:
					_headroom(k)
					if time.monotonic() - start > timeout:
						raise subprocess.TimeoutExpired(argv, timeout)
					try:
						proc.wait(timeout=0.05)
					except subprocess.TimeoutExpired:
						pass
				_check(k.QueryInformationJobObject(job, 9, c.byref(limits), c.sizeof(limits), None))
				return dict(rc=proc.returncode, seconds=round(time.monotonic() - start, 3),
							peak_mib=round(limits.peak_process / MIB, 2),
							tree_mib=round(limits.peak_job / MIB, 2), limit_mib=limit_mib)
			finally:
				if proc.poll() is None:
					proc.kill()
	finally:
		k.CloseHandle(job)


def logged(folder, stem, argv, *, limit_mib, timeout, env=None, cwd=None):
	"""Keep even a misbehaving child's output out of the supervisor's memory."""
	with (folder / (stem + '.out')).open('xb') as out, (folder / (stem + '.err')).open('xb') as err:
		return run(argv, limit_mib=limit_mib, timeout=timeout, cwd=cwd or folder, env=env,
				   stdout=out, stderr=err)


if __name__ == '__main__':
	if sys.argv[1:2] == ['--child']:
		if sys.stdin.buffer.read(1) != b'1':
			sys.exit(2)
		c.WinDLL('kernel32').SetErrorMode(0x0001 | 0x0002)  # no interactive crash dialogs
		rc = subprocess.call(sys.argv[2:], stdin=subprocess.DEVNULL)
		sys.exit(c.c_int32(rc).value)
	parser = argparse.ArgumentParser(description=__doc__)
	parser.add_argument('--limit-mib', type=int, default=512)
	parser.add_argument('--timeout', type=int, default=60)
	parser.add_argument('command', nargs='+')
	args = parser.parse_args()
	result = run(args.command, limit_mib=args.limit_mib, timeout=args.timeout)
	print(result, file=sys.stderr)
	sys.exit(c.c_int32(result['rc']).value)
