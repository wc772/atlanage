#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""直接编译 self-hosted/atlv1.at，检查自举汇编输出。"""
from __future__ import annotations

import hashlib
import os
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.abspath(__file__))
CC = os.path.join(ROOT, "AT-V2.exe")
OUT = os.path.join(ROOT, "_T2", "selfhost_direct.asm")
REF = os.path.join(ROOT, ".atcache", "tmp", "cc.asm")
MIN_BYTES = 8_000_000


def sha256(path: str) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def main() -> int:
    os.makedirs(os.path.dirname(OUT), exist_ok=True)
    t0 = time.time()
    with open(OUT, "wb") as f:
        cp = subprocess.run(
            [CC, "self-hosted/atlv1.at"],
            cwd=ROOT, stdout=f, stderr=subprocess.PIPE, timeout=1800,
        )
    dt = time.time() - t0
    size = os.path.getsize(OUT) if os.path.exists(OUT) else 0
    err = (cp.stderr or b"").decode("utf-8", "replace")
    tail = "\n".join(err.strip().splitlines()[-4:])
    print(f"exit={cp.returncode} bytes={size} elapsed={dt:.1f}s")
    if tail:
        print(tail)
    ok = cp.returncode == 0 and size >= MIN_BYTES
    if ok:
        with open(OUT, "rb") as f:
            head = f.read(80).decode("utf-8", "replace")
        ok = "Atlanage v1.0 generated assembly" in head
        if not ok:
            print("产物表头异常:", repr(head[:60]))
    if ok and os.path.exists(REF):
        a, b = sha256(OUT), sha256(REF)
        print("sha256(selfhost_direct) =", a)
        print("sha256(cc.asm)          =", b)
        if a == b:
            print("SELFHOST_DIRECT_OK hash==cc.asm")
        else:
            print("SELFHOST_DIRECT_OK hash differs (source may be newer than cc.asm)")
    elif ok:
        print("SELFHOST_DIRECT_OK (no cc.asm reference)")
    else:
        print("SELFHOST_DIRECT_FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
