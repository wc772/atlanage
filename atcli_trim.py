"""定期回收 Windows 构建进程中闲置的工作集页面。"""
import ctypes
from ctypes import wintypes
import os
import subprocess
import tempfile
import time


ROOT = os.path.dirname(os.path.abspath(__file__))
PROCESS_SET_QUOTA = 0x0100
PROCESS_QUERY_LIMITED_INFORMATION = 0x1000
TRIM_INTERVAL = 0.1


def _open_process(pid):
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.argtypes = [wintypes.DWORD, wintypes.BOOL, wintypes.DWORD]
    k32.OpenProcess.restype = wintypes.HANDLE
    return k32.OpenProcess(
        PROCESS_SET_QUOTA | PROCESS_QUERY_LIMITED_INFORMATION, False, pid)


def run_trimmed(argv, stdout, cwd=None, timeout=1800, env=None):
    """Run argv and periodically trim its working set.

    Returns a CompletedProcess-compatible object.  stderr is captured in a
    temporary file so a full compiler diagnostic stream cannot deadlock.
    """
    if os.name != "nt" or os.environ.get("ATL_TRIM_DISABLE") == "1":
        r = subprocess.run(
            argv, cwd=cwd or ROOT, stdout=stdout, stderr=subprocess.PIPE,
            timeout=timeout, env=env)
        return r

    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    psapi = ctypes.WinDLL("psapi", use_last_error=True)
    k32.CloseHandle.argtypes = [wintypes.HANDLE]
    psapi.EmptyWorkingSet.argtypes = [wintypes.HANDLE]
    psapi.EmptyWorkingSet.restype = wintypes.BOOL

    run_env = os.environ.copy() if env is None else env.copy()
    run_env.setdefault("ATL_GC", "0")
    t0 = time.time()
    proc = None
    with tempfile.TemporaryFile() as err_file:
        try:
            proc = subprocess.Popen(
                argv, cwd=cwd or ROOT, stdout=stdout, stderr=err_file,
                env=run_env)
            handle = _open_process(proc.pid)
            while proc.poll() is None:
                if handle:
                    psapi.EmptyWorkingSet(handle)
                if time.time() - t0 > timeout:
                    proc.kill()
                    proc.wait()
                    err_file.seek(0)
                    return subprocess.CompletedProcess(
                        argv, -999, None,
                        err_file.read() + b"\n<timeout>\n")
                time.sleep(TRIM_INTERVAL)
            proc.wait()
            if handle:
                k32.CloseHandle(handle)
            err_file.seek(0)
            err = err_file.read()
        except Exception:
            if proc is not None and proc.poll() is None:
                proc.kill()
                proc.wait()
            raise
    return subprocess.CompletedProcess(argv, proc.returncode, None, err)
