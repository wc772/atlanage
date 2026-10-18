#!/usr/bin/env python3

import hashlib
import json
import os
import shutil
import subprocess
import sys
import threading
import time
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass, field

ROOT = os.path.dirname(os.path.abspath(__file__))
CACHE_DIR = ".atcache"
STATE_FILE = os.path.join(CACHE_DIR, "state.json")

class BuildError(Exception):
    pass

def _log(msg):
    print(msg, flush=True)

def file_fingerprint(path):

    if not os.path.exists(path):
        return "missing"
    h = hashlib.md5()
    try:
        with open(path, "rb") as f:
            while True:
                chunk = f.read(1 << 20)
                if not chunk:
                    break
                h.update(chunk)
    except OSError:
        return "unreadable"
    return h.hexdigest()

@dataclass
class Node:

    name: str
    desc: str = ""
    deps: list = field(default_factory=list)
    inputs: list = field(default_factory=list)
    outputs: list = field(default_factory=list)
    cmd: object = None
    size_min: int = None
    verify: object = None
    side_effect: bool = False
    always: bool = False
    cwd: str = None
    creates: list = field(default_factory=list)
    sandbox: bool = False

    def fingerprint(self, ctx):

        h = hashlib.md5()
        h.update(self.name.encode())
        if self.cmd:
            try:
                argv = self.cmd(ctx)
            except Exception as e:
                argv = ["<cmd-error>", str(e)]
            h.update(json.dumps(argv, ensure_ascii=False).encode())
        for f in self.inputs:
            h.update(("%s=%s" % (f, file_fingerprint(os.path.join(ROOT, f)))).encode())
        for d in sorted(self.deps):
            h.update(("%s@%s" % (d, ctx.known.get(d, "?"))).encode())
        if self.size_min is not None:
            h.update(str(self.size_min).encode())
        return h.hexdigest()

class Ctx:

    def __init__(self, verbose=False, dry=False):
        self.verbose = verbose
        self.dry = dry
        self.known = {}
        self.built = set()
        self.skipped = set()
        self.verified = set()
        self.warnings = []
        self.times = {}
        self.lock = threading.Lock()
        self._load_state()

    def p(self, *parts):
        return os.path.join(ROOT, *parts)

    def exists(self, rel):
        return os.path.exists(self.p(rel))

    def _load_state(self):
        try:
            with open(self.p(STATE_FILE), encoding="utf-8") as f:
                self.state = json.load(f)
        except (OSError, ValueError):
            self.state = {"nodes": {}}

    def save_state(self):
        os.makedirs(self.p(CACHE_DIR), exist_ok=True)
        self.state["_说明"] = "ATCLI 增量构建缓存; 删除本目录即全量重建"
        self.state["_updated"] = time.strftime("%Y-%m-%d %H:%M:%S")
        tmp = self.p(STATE_FILE) + ".tmp"
        with open(tmp, "w", encoding="utf-8") as f:
            json.dump(self.state, f, ensure_ascii=False, indent=1)
        os.replace(tmp, self.p(STATE_FILE))

    def cached_ok(self, node):

        rec = self.state.get("nodes", {}).get(node.name)
        if not rec or rec.get("fp") != self.known.get(node.name):
            return False, "指纹变化"
        for o in node.outputs:
            if not self.exists(o):
                return False, "产物缺失 " + o
            if node.size_min is not None and os.path.getsize(self.p(o)) < node.size_min:
                return False, "产物过小 " + o
        return True, "命中"

    def record(self, node):
        self.state.setdefault("nodes", {})[node.name] = {
            "fp": self.known.get(node.name),
            "outputs": {o: file_fingerprint(self.p(o)) for o in node.outputs},
            "time": self.times.get(node.name),
            "when": time.strftime("%Y-%m-%d %H:%M:%S"),
        }

    def run(self, argv, cwd=None, timeout=1800, capture=False, shell=False):

        if self.dry:
            _log("      [dry-run] " + " ".join(argv))
            return 0, b"", b""
        if self.verbose:
            _log("      $ " + " ".join(argv))
        try:
            if capture:
                r = subprocess.run(argv, cwd=cwd or ROOT, timeout=timeout,
                                   capture_output=True, shell=shell)
                return r.returncode, r.stdout, r.stderr
            r = subprocess.run(argv, cwd=cwd or ROOT, timeout=timeout,
                               stdout=subprocess.PIPE, stderr=subprocess.PIPE, shell=shell)
            return r.returncode, r.stdout, r.stderr
        except subprocess.TimeoutExpired:
            return -999, b"", b"<timeout>"
        except FileNotFoundError as e:
            return -998, b"", str(e).encode()

def _run_sandboxed(node, ctx, argv):

    from atcli_sandbox import Sandbox

    inputs = list(node.inputs)
    if node.cwd:

        inputs = [os.path.join(node.cwd, f).replace("\\", "/")
                  if not f.startswith(node.cwd) else f for f in inputs]
    try:
        with Sandbox(node.name) as sb:
            sb.stage(inputs)
            rc, out, err, dt = sb.run(argv, dry=ctx.dry)
            if rc == 0:
                undeclared = sb.collect(node.outputs)
            else:
                undeclared = []
        return rc, out, err, undeclared
    except Exception as e:
        return -997, b"", ("沙箱异常: %s" % e).encode(), []

class Graph:

    def __init__(self, nodes):
        self.nodes = {}
        for n in nodes:
            if n.name in self.nodes:
                raise BuildError("节点重名: " + n.name)
            self.nodes[n.name] = n
        self._validate()

    def _validate(self):
        for n in self.nodes.values():
            for d in n.deps:
                if d not in self.nodes:
                    raise BuildError("节点 %s 依赖不存在的节点 %s" % (n.name, d))

            if n.sandbox:
                have = set(x.replace("\\", "/") for x in n.inputs)
                for d in n.deps:
                    for o in self.nodes[d].outputs:
                        oo = o.replace("\\", "/")
                        if oo not in have:
                            raise BuildError(
                                "节点 %s 开了沙箱, 但未把依赖 %s 的产物 %s 列进 inputs "
                                "—— 沙箱不会镜像它, 执行必然失败" % (n.name, d, oo))
        cyc = self._find_cycle()
        if cyc:
            raise BuildError("依赖图存在环: " + " -> ".join(cyc))

    def _find_cycle(self):
        WHITE, GREY, BLACK = 0, 1, 2
        color = {k: WHITE for k in self.nodes}
        stack = []

        def dfs(u):
            color[u] = GREY
            stack.append(u)
            for v in self.nodes[u].deps:
                if color[v] == GREY:
                    return stack[stack.index(v):] + [v]
                if color[v] == WHITE:
                    r = dfs(v)
                    if r:
                        return r
            stack.pop()
            color[u] = BLACK
            return None

        for k in self.nodes:
            if color[k] == WHITE:
                r = dfs(k)
                if r:
                    return r
        return None

    def closure(self, targets):

        seen, order = set(), []

        def visit(name):
            if name in seen:
                return
            seen.add(name)
            for d in self.nodes[name].deps:
                visit(d)
            order.append(name)

        for t in targets:
            if t not in self.nodes:
                raise BuildError("未知目标: " + t + "（可用: atcli graph 查看）")
            visit(t)
        return order

    def build(self, targets, ctx, jobs=1, force=False):

        order = self.closure(targets)
        pending = set(order)
        done, failed = set(), {}
        report = {"executed": [], "skipped": [], "failed": [], "verified": []}

        for name in order:
            ctx.known[name] = self.nodes[name].fingerprint(ctx)

        while pending:
            ready = [n for n in order if n in pending
                     and all(d in done for d in self.nodes[n].deps)]
            if not ready:
                if failed:
                    break
                raise BuildError("调度死锁: " + ", ".join(sorted(pending)))

            runnable = []
            for n in ready:
                if any(d in failed for d in self.nodes[n].deps):
                    failed[n] = "上游失败: " + ",".join(d for d in self.nodes[n].deps if d in failed)
                    pending.discard(n)
                    report["failed"].append((n, failed[n]))
                else:
                    runnable.append(n)
            if not runnable:
                continue

            wave = runnable[:max(1, jobs)]
            results = {}
            if jobs > 1 and len(wave) > 1:
                with ThreadPoolExecutor(max_workers=len(wave)) as ex:
                    futs = {ex.submit(self._run_one, self.nodes[n], ctx, force): n for n in wave}
                    for f in futs:
                        n = futs[f]
                        results[n] = f.result()
            else:
                for n in wave:
                    results[n] = self._run_one(self.nodes[n], ctx, force)

            for n in wave:
                pending.discard(n)
                ok, why = results[n]
                if ok:
                    done.add(n)
                    if n in ctx.built:
                        report["executed"].append(n)
                    else:
                        report["skipped"].append(n)
                else:
                    failed[n] = why
                    report["failed"].append((n, why))
                    if ctx.times.get(n) is not None:
                        report["executed"].append(n)

        report["verified"] = sorted(ctx.verified)
        return (len(failed) == 0), report

    def _run_one(self, node, ctx, force):
        t0 = time.time()

        if node.cmd is None and node.verify is not None:
            if ctx.dry:
                with ctx.lock:
                    ctx.skipped.add(node.name)
                _log("  [%s] %s  [dry-run 跳过校验]" % (node.name, node.desc or ""))
                return True, "dry-run"
            with ctx.lock:
                ctx.built.add(node.name)
            _log("  [%s] %s" % (node.name, node.desc or ""))
            ok, why = node.verify(ctx)
            with ctx.lock:
                ctx.times[node.name] = time.time() - t0
            if not ok:
                _log("      ! 校验失败: " + why)
                return False, "校验失败: " + why
            with ctx.lock:
                ctx.verified.add(node.name)
            _log("      ✓ %s  %.1fs" % (why, time.time() - t0))
            return True, "已执行"

        want = force or node.always or node.side_effect
        if not want:
            ok, why = ctx.cached_ok(node)
            if ok:
                with ctx.lock:
                    ctx.skipped.add(node.name)
                    ctx.times[node.name] = None
                return True, "缓存命中"
        if node.cmd is None:
            with ctx.lock:
                ctx.skipped.add(node.name)
            return True, "无命令"

        argv = node.cmd(ctx)
        if argv is None:
            with ctx.lock:
                ctx.skipped.add(node.name)
            return True, "跳过"

        with ctx.lock:
            ctx.built.add(node.name)
        _log("  [%s] %s%s" % (node.name, node.desc or "",
                              "  [沙箱]" if node.sandbox else ""))
        if node.sandbox:
            rc, out, err, undeclared = _run_sandboxed(node, ctx, argv)
        else:
            rc, out, err = ctx.run(argv, cwd=ctx.p(node.cwd) if node.cwd else None,
                                   capture=True)
            undeclared = []
        dt = time.time() - t0
        with ctx.lock:
            ctx.times[node.name] = dt
        if rc != 0:
            tail = (err or out or b"").decode("utf-8", "replace").strip().splitlines()
            for l in tail[-6:]:
                _log("      ! " + l[:150])
            return False, "命令失败 rc=%d" % rc
        for f in undeclared:
            _log("      ⚠ 未声明产物(warning): %s" % f)
            with ctx.lock:
                ctx.warnings.append((node.name, f))

        for o in node.outputs:
            if not ctx.exists(o):
                return False, "未产出 " + o
            if node.size_min is not None:
                n = os.path.getsize(ctx.p(o))
                if n < node.size_min:
                    return False, ("产物过小 %s = %d B (要求 >= %d) —— "
                                   "疑似残缺链接，拒绝接受" % (o, n, node.size_min))
        if node.verify:
            try:
                ok, why = node.verify(ctx)
            except Exception as e:
                return False, "校验异常: %s" % e
            if not ok:
                return False, "校验失败: " + why
            with ctx.lock:
                ctx.verified.add(node.name)
        ctx.record(node)
        _log("      ✓ %s  %.1fs" % (node.outputs[0] if node.outputs else node.name, dt))
        return True, "已执行"

    def to_dot(self):
        lines = ["digraph atbuild {", '  rankdir=LR;',
                 '  node [shape=box, fontname="Consolas"];']
        for n in self.nodes.values():
            label = n.name + ("\\n" + n.desc if n.desc else "")
            lines.append('  "%s" [label="%s"];' % (n.name, label))
        for n in self.nodes.values():
            for d in n.deps:
                lines.append('  "%s" -> "%s";' % (d, n.name))
        lines.append("}")
        return "\n".join(lines)

    def levels(self):

        depth = {}

        def d(name):
            if name in depth:
                return depth[name]
            depth[name] = 0
            depth[name] = max([d(x) for x in self.nodes[name].deps], default=-1) + 1
            return depth[name]

        for k in self.nodes:
            d(k)
        out = {}
        for k, v in depth.items():
            out.setdefault(v, []).append(k)
        return out

