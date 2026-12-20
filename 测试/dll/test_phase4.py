#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""系统.卸载库 / FreeLibrary / 反复加载卸载 / 无残留线程。"""
import ctypes
import os
import subprocess
import sys
import time
from ctypes import wintypes
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
CC = Path(os.environ.get("ATL_CC", str(ROOT / "AT-V2.exe")))
OUT = ROOT / "temp" / "dll_phase4"
SRC = ROOT / "测试" / "dll"

CYCLES = 16


def run(argv, cwd=None, **kw):
    return subprocess.run([str(x) for x in argv], cwd=cwd or ROOT, capture_output=True, **kw)


def compile_at(mode, src, out):
    r = run([CC, mode, str(src), "-out=" + str(out)], timeout=300)
    if r.returncode != 0 or not out.exists():
        sys.stderr.write((r.stderr or b"").decode("utf-8", "replace")[-3000:])
        raise SystemExit("编译失败: %s %s" % (mode, src))


TH32CS_SNAPTHREAD = 0x00000004


class THREADENTRY32(ctypes.Structure):
    _fields_ = [
        ("dwSize", wintypes.DWORD),
        ("cntUsage", wintypes.DWORD),
        ("th32ThreadID", wintypes.DWORD),
        ("th32OwnerProcessID", wintypes.DWORD),
        ("tpBasePri", wintypes.LONG),
        ("tpDeltaPri", wintypes.LONG),
        ("dwFlags", wintypes.DWORD),
    ]


class PROCESS_MEMORY_COUNTERS_EX(ctypes.Structure):
    _fields_ = [
        ("cb", wintypes.DWORD),
        ("PageFaultCount", wintypes.DWORD),
        ("PeakWorkingSetSize", ctypes.c_size_t),
        ("WorkingSetSize", ctypes.c_size_t),
        ("QuotaPeakPagedPoolUsage", ctypes.c_size_t),
        ("QuotaPagedPoolUsage", ctypes.c_size_t),
        ("QuotaPeakNonPagedPoolUsage", ctypes.c_size_t),
        ("QuotaNonPagedPoolUsage", ctypes.c_size_t),
        ("PagefileUsage", ctypes.c_size_t),
        ("PeakPagefileUsage", ctypes.c_size_t),
        ("PrivateUsage", ctypes.c_size_t),
    ]


def thread_count(k32):
    snap = k32.CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0)
    if snap == -1:
        return -1
    entry = THREADENTRY32()
    entry.dwSize = ctypes.sizeof(THREADENTRY32)
    pid = k32.GetCurrentProcessId()
    n = 0
    ok = k32.Thread32First(snap, ctypes.byref(entry))
    while ok:
        if entry.th32OwnerProcessID == pid:
            n += 1
        ok = k32.Thread32Next(snap, ctypes.byref(entry))
    k32.CloseHandle(snap)
    return n


def private_usage():
    psapi = ctypes.WinDLL("psapi", use_last_error=True)
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    psapi.GetProcessMemoryInfo.argtypes = [
        wintypes.HANDLE, ctypes.POINTER(PROCESS_MEMORY_COUNTERS_EX), wintypes.DWORD]
    psapi.GetProcessMemoryInfo.restype = wintypes.BOOL
    k32.GetCurrentProcess.restype = wintypes.HANDLE
    counters = PROCESS_MEMORY_COUNTERS_EX()
    counters.cb = ctypes.sizeof(PROCESS_MEMORY_COUNTERS_EX)
    if not psapi.GetProcessMemoryInfo(
            k32.GetCurrentProcess(), ctypes.byref(counters), counters.cb):
        return 0
    return counters.PrivateUsage


def main():
    OUT.mkdir(parents=True, exist_ok=True)
    dll = OUT / "atlcycle.dll"
    host = OUT / "host.exe"
    compile_at("-dll", SRC / "生命周期.at", dll)
    compile_at("-exe", SRC / "卸载宿主.at", host)

    r = run([host], cwd=OUT, timeout=120)
    text = (r.stdout or b"").decode("utf-8", "replace")
    if r.returncode != 0 or "HOST_UNLOAD_OK" not in text or "HOST_RC=0" not in text:
        sys.stderr.write(text)
        sys.stderr.write((r.stderr or b"").decode("utf-8", "replace"))
        raise SystemExit("AT 宿主加载/卸载失败")
    loads = text.count("at-dll-cycle-loaded")
    if loads != 2:
        raise SystemExit("DLL 顶层代码执行次数 = %d（期望 2）" % loads)
    print("AT host load/unload/reload OK")

    taskdll = OUT / "attask.dll"
    compile_at("-dll", SRC / "任务导出.at", taskdll)
    td = ctypes.WinDLL(str(taskdll))
    td.ATTaskRun.argtypes = [ctypes.c_int64]
    td.ATTaskRun.restype = ctypes.c_int64
    n = td.ATTaskRun(0)
    if n != 2:
        raise SystemExit("DLL 内任务/线程失败: 计数 = %d（期望 2）" % n)
    print("DLL 内惰性任务/线程 OK（导出内 进程.创建 ×2 → 等待 → 计数 2）")

    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.GetCurrentProcessId.restype = wintypes.DWORD
    k32.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
    k32.Thread32First.argtypes = [wintypes.HANDLE, ctypes.POINTER(THREADENTRY32)]
    k32.Thread32Next.argtypes = [wintypes.HANDLE, ctypes.POINTER(THREADENTRY32)]
    k32.FreeLibrary.argtypes = [ctypes.c_void_p]
    k32.FreeLibrary.restype = wintypes.BOOL

    base_threads = thread_count(k32)
    seen = 0
    for i in range(CYCLES):
        h = ctypes.WinDLL(str(dll))
        fn = h.ATCycle
        fn.argtypes = [ctypes.c_int64]
        fn.restype = ctypes.c_int64
        if fn(i) != i + 1:
            raise SystemExit("第 %d 次加载调用失败" % i)
        seen += 1
        if not k32.FreeLibrary(ctypes.c_void_p(h._handle)):
            raise SystemExit("FreeLibrary 失败(第 %d 次)" % i)

    time.sleep(0.3)
    after = thread_count(k32)
    if base_threads > 0 and after != base_threads:
        raise SystemExit("卸载后线程数变化：%d → %d" % (base_threads, after))
    print("ctypes 反复加载/卸载 %d 次 OK（线程 %d → %d）" % (seen, base_threads, after))

    # 多 DLL 隔离：同时加载两个 AT DLL，各自顶层代码/状态互不干扰
    dllA = OUT / "atiso_a.dll"
    dllB = OUT / "atiso_b.dll"
    compile_at("-dll", SRC / "基础.at", dllA)
    compile_at("-dll", SRC / "生命周期.at", dllB)
    a = ctypes.WinDLL(str(dllA))
    b = ctypes.WinDLL(str(dllB))
    a.ATAdd.argtypes = [ctypes.c_int64, ctypes.c_int64]
    a.ATAdd.restype = ctypes.c_int64
    b.ATCycle.argtypes = [ctypes.c_int64]
    b.ATCycle.restype = ctypes.c_int64
    if a.ATAdd(20, 22) != 42:
        raise SystemExit("多 DLL 隔离: A 调用失败")
    if b.ATCycle(41) != 42:
        raise SystemExit("多 DLL 隔离: B 调用失败")
    k32.FreeLibrary.argtypes = [ctypes.c_void_p]
    if not k32.FreeLibrary(ctypes.c_void_p(a._handle)):
        raise SystemExit("多 DLL 隔离: 卸载 A 失败")
    if b.ATCycle(1) != 2:
        raise SystemExit("多 DLL 隔离: 卸载 A 后 B 受到影响")
    k32.FreeLibrary(ctypes.c_void_p(b._handle))
    print("多 DLL 隔离 OK（A/B 同时驻留、独立卸载）")

    # -dll -gc：DLL 内 GC 可启用，反复加载/卸载后 arena/大堆必须释放。
    gcdll = OUT / "atgc.dll"
    r = run([CC, "-dll", SRC / "结构导出.at", "-gc", "-out=" + str(gcdll)],
            timeout=300)
    if r.returncode != 0 or not gcdll.exists():
        sys.stderr.write((r.stderr or b"").decode("utf-8", "replace")[-3000:])
        raise SystemExit("-dll -gc 编译失败")
    before_gc = private_usage()
    gc_calls = 0
    for i in range(8):
        g = ctypes.WinDLL(str(gcdll))
        g.ATVecMake.argtypes = [ctypes.c_float] * 3
        g.ATVecMake.restype = ctypes.c_void_p
        for j in range(4000):
            if g.ATVecMake(1.0, 2.0, 3.0):
                gc_calls += 1
        if not k32.FreeLibrary(ctypes.c_void_p(g._handle)):
            raise SystemExit("-dll -gc FreeLibrary 失败(第 %d 次)" % i)
    time.sleep(0.3)
    after_gc = private_usage()
    gc_growth = after_gc - before_gc
    if after_gc and gc_growth > 32 * 1024 * 1024:
        raise SystemExit("-dll -gc 反复加载卸载泄漏过高: %d MB" % (gc_growth // (1024 * 1024)))
    print("-dll -gc 加载/卸载 OK（%d 次分配，私有内存增长 %d MB）"
          % (gc_calls, gc_growth // (1024 * 1024)))

    # 惰性调度器启动/停机：DLL 内 异步/等待 任务 → 首次使用才起线程池；
    # FreeLibrary 触发 DllMain(DLL_PROCESS_DETACH) → atl_sched_stop 回收线程。
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.GetCurrentProcessId.restype = wintypes.DWORD
    k32.CreateToolhelp32Snapshot.restype = wintypes.HANDLE
    k32.Thread32First.argtypes = [wintypes.HANDLE, ctypes.POINTER(THREADENTRY32)]
    k32.Thread32Next.argtypes = [wintypes.HANDLE, ctypes.POINTER(THREADENTRY32)]
    k32.FreeLibrary.argtypes = [ctypes.c_void_p]
    k32.FreeLibrary.restype = wintypes.BOOL
    asyncdll = OUT / "atasync.dll"
    compile_at("-dll", SRC / "异步导出.at", asyncdll)
    time.sleep(0.5)          # 让前面用例的线程完全退出，避免基线被污染
    base2 = thread_count(k32)
    ad = ctypes.WinDLL(str(asyncdll))
    ad.ATAsyncRun.argtypes = [ctypes.c_int64]
    ad.ATAsyncRun.restype = ctypes.c_int64
    got = ad.ATAsyncRun(7)
    if got != 809:
        raise SystemExit("DLL 内 异步/等待 任务失败: %d（期望 809）" % got)
    time.sleep(0.3)
    during = thread_count(k32)
    if during <= base2:
        raise SystemExit("惰性调度器未启动线程池：%d → %d" % (base2, during))
    if not k32.FreeLibrary(ctypes.c_void_p(ad._handle)):
        raise SystemExit("异步 DLL FreeLibrary 失败")
    time.sleep(0.6)
    after2 = thread_count(k32)
    if after2 > base2:
        raise SystemExit("调度器停机后线程未回收：%d → %d" % (base2, after2))
    print("DLL 惰性调度器 OK（异步任务 809，线程 %d → %d → %d）" % (base2, during, after2))
    print("PHASE4_LIFECYCLE_OK")


if __name__ == "__main__":
    main()
