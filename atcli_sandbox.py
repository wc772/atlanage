#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""在隔离目录中执行构建，检查未声明的输入和产物一致性。"""
import os
import shutil
import subprocess
import time

ROOT = os.path.dirname(os.path.abspath(__file__))
SANDBOX_ROOT = os.path.join(ROOT, ".atcache", "sandbox")

# 允许在沙箱里直接使用（镜像进沙箱）的工具/可执行文件白名单
TOOL_WHITELIST = [
    "atlc.exe", "AT-V1_gen2p.exe", "AT-V2.exe", "nasm",
]
# 允许从仓库外借用的工具（解释器与系统命令）：沙箱不镜像，直接按原名调用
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
    """一次沙箱执行上下文"""

    def __init__(self, node_name, keep=False):
        self.name = node_name
        self.dir = os.path.join(SANDBOX_ROOT, node_name.replace("/", "_").replace("\\", "_"))
        self.keep = keep or os.environ.get("SANDBOX_KEEP") == "1"
        self.staged = []          # 镜像进沙箱的相对路径
        self.declared_out = []    # 声明的产物（相对路径）
        self.undeclared = []      # 沙箱内出现但未声明的文件（隐式输出）
        self.snap_before = set()

    # 生命周期
    def __enter__(self):
        shutil.rmtree(self.dir, ignore_errors=True)
        os.makedirs(self.dir, exist_ok=True)
        return self

    def __exit__(self, *exc):
        if not self.keep:
            shutil.rmtree(self.dir, ignore_errors=True)
        return False

    # 镜像
    def _mirror(self, rel):
        """把仓库里的 rel 镜像到沙箱同名位置（硬链接优先；目录跳过）"""
        rel = rel.replace("\\", "/")
        src = rel if os.path.isabs(rel) else os.path.join(ROOT, rel)
        if not os.path.exists(src):
            return False
        if os.path.isdir(src):
            return False          # 目录不镜像（调用方应逐个文件列出）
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
        """镜像声明过的输入（+ 工具白名单）"""
        for r in rel_paths:
            self._mirror(r)
        if tools:
            for t in TOOL_WHITELIST:
                if os.path.exists(os.path.join(ROOT, t)):
                    self._mirror(t)
        # 解释器与 helper 脚本需要可见（按相对路径调用；只镜像文件, 跳过 __pycache__ 等目录）
        for d in ("atcli_helpers",):
            p = os.path.join(ROOT, d)
            if os.path.isdir(p):
                for f in os.listdir(p):
                    fp = os.path.join(p, f)
                    if os.path.isfile(fp):
                        self._mirror(os.path.join(d, f))
        return self

    # 快照（用于未声明产物检测）
    def snapshot(self):
        s = set()
        for base, _dirs, files in os.walk(self.dir):
            for f in files:
                rel = os.path.relpath(os.path.join(base, f), self.dir).replace("\\", "/")
                s.add(rel)
        return s

    # 执行
    def run(self, argv, timeout=1800, dry=False):
        """在沙箱内执行命令（cwd=沙箱根）"""
        argv = list(argv)
        argv = [self._rebase(a) for a in argv]
        self.snap_before = self.snapshot()
        t0 = time.time()
        if dry:
            # 直接执行和沙箱执行共用 dry-run 标志。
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
        """仓库内的绝对路径 → 沙箱内同名路径。"""
        if not isinstance(a, str):
            return a
        norm = os.path.normpath(a.replace("\\", "/")).replace("\\", "/")
        sb_dir = self.dir.replace("\\", "/")
        if norm == sb_dir or norm.startswith(sb_dir + "/"):
            return a                      # 已在沙箱内
        root_norm = ROOT.replace("\\", "/")
        if norm.startswith(root_norm + "/"):
            rel = norm[len(root_norm) + 1:]
            if rel.startswith(".atcache/"):
                return a                  # 沙箱自身的中间目录，不做映射
            return os.path.join(self.dir, rel)
        if norm == root_norm:
            return self.dir
        return a

    # 归档
    def collect(self, outputs):
        """将声明的产物复制回项目目录，检查未声明的输出文件。"""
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
        # helper 中间产物若不声明, 也应被报出（这正是隐式输出的检测价值）;
        # 但解释器字节码缓存属于噪声, 过滤掉
        self.undeclared = [f for f in new
                           if f not in declared and not _is_noise(f)]
        return self.undeclared

    def missing(self):
        """声明了但沙箱里没有的产物"""
        return [o for o in self.declared_out
                if not os.path.exists(os.path.join(self.dir, o))]


# 复现性校验
def repro_check(name, argv, inputs, outputs, timeout=1800):
    """同一命令在干净沙箱跑两次，比对产物哈希。

    这是"可重现构建"的最小判据: 相同输入 + 相同命令 → 相同产物。
    不一致通常意味着: 嵌入了时间戳/随机数/绝对路径/未声明输入。
    """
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
