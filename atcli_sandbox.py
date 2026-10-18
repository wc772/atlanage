#!/usr/bin/env python3

import os
import shutil
import subprocess
import time

ROOT = os.path.dirname(os.path.abspath(__file__))
SANDBOX_ROOT = os.path.join(ROOT, ".atcache", "sandbox")

TOOL_WHITELIST = [
    "AT-V2.exe", "python",
]

EXTERNAL_TOOLS = {"python", "python3", "py", "nasm", "cmd", "powershell"}

LINK = os.environ.get("SANDBOX_LINK", "1") != "0"

NOISE_SUFFIX = (".pyc", ".pyo")
NOISE_DIRS = ("__pycache__/", ".pytest_cache/", ".mypy_cache/")

def _is_noise(rel):
    r = rel.replace("\\", "/")
    if r.endswith(NOISE_SUFFIX):
        return True
    return any(d in r for d in NOISE_DIRS)

class SandboxError(Exception):
    pass

class Sandbox:

    def __init__(self, node_name, keep=False):
        self.name = node_name
        self.dir = os.path.join(SANDBOX_ROOT, node_name.replace("/", "_").replace("\\", "_"))
        self.keep = keep or os.environ.get("SANDBOX_KEEP") == "1"
        self.staged = []
        self.declared_out = []
        self.undeclared = []
        self.snap_before = set()

    def __enter__(self):
        shutil.rmtree(self.dir, ignore_errors=True)
        os.makedirs(self.dir, exist_ok=True)
        return self

    def __exit__(self, *exc):
        if not self.keep:
            shutil.rmtree(self.dir, ignore_errors=True)
        return False

    def _mirror(self, rel):

        rel = rel.replace("\\", "/")
        src = rel if os.path.isabs(rel) else os.path.join(ROOT, rel)
        if not os.path.exists(src):
            return False
        if os.path.isdir(src):
            return False
        dst = os.path.join(self.dir, rel)
        os.makedirs(os.path.dirname(dst), exist_ok=True)
        if os.path.exists(dst):
            return True
        try:
            if LINK:
                os.link(src, dst)
            else:
                shutil.copy2(src, dst)
        except OSError:
            shutil.copy2(src, dst)
        self.staged.append(rel)
        return True

    def stage(self, rel_paths, tools=True):

        for r in rel_paths:
            self._mirror(r)
        if tools:
            for t in TOOL_WHITELIST:
                if os.path.exists(os.path.join(ROOT, t)):
                    self._mirror(t)

        for d in ("构建辅助",):
            p = os.path.join(ROOT, d)
            if os.path.isdir(p):
                for f in os.listdir(p):
                    fp = os.path.join(p, f)
                    if os.path.isfile(fp):
                        self._mirror(os.path.join(d, f))
        return self

    def snapshot(self):
        s = set()
        for base, _dirs, files in os.walk(self.dir):
            for f in files:
                rel = os.path.relpath(os.path.join(base, f), self.dir).replace("\\", "/")
                s.add(rel)
        return s

    def run(self, argv, timeout=1800, dry=False):

        argv = list(argv)

        argv = [self._rebase(a) for a in argv]
        self.snap_before = self.snapshot()
        t0 = time.time()
        if dry:

            return 0, b"", b"", time.time() - t0
        try:
            r = subprocess.run(argv, cwd=self.dir, timeout=timeout,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            return r.returncode, r.stdout, r.stderr, time.time() - t0
        except subprocess.TimeoutExpired:
            return -999, b"", b"<timeout>", time.time() - t0
        except FileNotFoundError as e:
            return -998, b"", str(e).encode(), time.time() - t0

    def _rebase(self, a):

        if not isinstance(a, str):
            return a
        norm = os.path.normpath(a.replace("\\", "/")).replace("\\", "/")
        sb_dir = self.dir.replace("\\", "/")
        if norm == sb_dir or norm.startswith(sb_dir + "/"):
            return a
        root_norm = ROOT.replace("\\", "/")
        if norm.startswith(root_norm + "/"):
            rel = norm[len(root_norm) + 1:]
            if rel.startswith(".atcache/"):
                return a
            return os.path.join(self.dir, rel)
        if norm == root_norm:
            return self.dir
        return a

    def collect(self, outputs):

        self.declared_out = [o.replace("\\", "/") for o in outputs]
        for rel in self.declared_out:
            sp = os.path.join(self.dir, rel)
            if not os.path.exists(sp):
                continue
            dp = os.path.join(ROOT, rel)
            os.makedirs(os.path.dirname(dp), exist_ok=True)
            shutil.copy2(sp, dp)
        after = self.snapshot()
        new = sorted(after - self.snap_before)
        declared = set(self.declared_out)

        self.undeclared = [f for f in new
                           if f not in declared and not _is_noise(f)]
        return self.undeclared

    def missing(self):

        return [o for o in self.declared_out
                if not os.path.exists(os.path.join(self.dir, o))]

def repro_check(name, argv, inputs, outputs, timeout=1800):

    import hashlib

    def h(path):
        with open(path, "rb") as f:
            return hashlib.md5(f.read()).hexdigest()

    digests = []
    for i in (0, 1):
        with Sandbox("%s_repro%d" % (name, i)) as sb:
            sb.stage(inputs)
            rc, out, err, dt = sb.run(argv, timeout=timeout)
            if rc != 0:
                tail = (err or out or b"").decode("utf-8", "replace").strip().splitlines()
                return False, "第 %d 次执行失败 rc=%d: %s" % (
                    i + 1, rc, tail[-1][:160] if tail else "")
            miss = sb.missing()
            if miss:
                return False, "第 %d 次缺少产物: %s" % (i + 1, ", ".join(miss))
            digests.append({o: h(os.path.join(sb.dir, o)) for o in outputs})
    ok = digests[0] == digests[1]
    if ok:
        return True, "两次产物逐字节一致: " + ", ".join(
            "%s=%s" % (o, digests[0][o][:12]) for o in outputs)
    diff = [o for o in outputs if digests[0].get(o) != digests[1].get(o)]
    return False, "产物不可重现: " + ", ".join(diff)

if __name__ == "__main__":
    import sys
    sys.stdout.reconfigure(encoding="utf-8")
    print("沙箱根: %s" % SANDBOX_ROOT)
    print("模式  : %s" % ("硬链接(零拷贝)" if LINK else "复制"))
