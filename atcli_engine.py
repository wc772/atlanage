#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""按依赖图调度构建，复用缓存并检查产物大小和可执行性。"""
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
    """构建失败（带节点名与原因）"""


def _log(msg):
    print(msg, flush=True)


# 文件指纹
def file_fingerprint(path):
    """文件指纹 = 内容 md5（纯内容，不用 mtime）

    刻意不含 mtime: 安装步骤会刷新可执行文件的 mtime 但内容不变，
    若把 mtime 计入指纹就会出现"装完又被判定过期、每轮重复全量重建"。
    内容哈希才是正确判据（本项目节点输入都在 MB 量级，成本可接受）。
    """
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


# 节点
@dataclass
class Node:
    """一个构建节点。"""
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
    creates: list = field(default_factory=list)   # 运行期产物（也纳入交付检查）
    sandbox: bool = False                          # 在隔离沙箱内执行 + 检测未声明产物
    env_inputs: tuple = ()                         # 计入指纹的环境变量名（按名排序）
    # opt-in：调度仍依赖上游成功，但只按声明的接口产物内容决定是否重编。
    # {上游节点名: (相对路径, 指纹函数)}。普通依赖的语义和缓存格式不变。
    interface_deps: dict = field(default_factory=dict)

    def fingerprint(self, ctx):
        """节点指纹 = 命令 + 输入文件指纹 + 声明的环境变量 + 依赖节点指纹

        env_inputs 只在**显式声明**时计入（未声明的变量变化不影响指纹）；
        按变量名排序，声明顺序不影响结果。未设置 / 空串 / 非空值是三种
        不同状态（空串不等于未设置），用 JSON 的 null / "" / 字符串区分。
        """
        h = hashlib.md5()
        h.update(self.name.encode())
        if self.cmd:
            try:
                argv = self.cmd(ctx)
            except Exception as e:            # 命令构造失败也要进指纹（会立即报错）
                argv = ["<cmd-error>", str(e)]
            h.update(json.dumps(argv, ensure_ascii=False).encode())
        projections = {path: fn for path, fn in self.interface_deps.values()}
        for f in self.inputs:
            path = os.path.join(ROOT, f)
            if f in projections:
                fp = projections[f](path) if os.path.isfile(path) else 'missing'
                h.update(json.dumps(['interface', f, fp], ensure_ascii=False).encode())
            else:
                h.update(("%s=%s" % (f, file_fingerprint(path))).encode())
        for var in sorted(set(self.env_inputs or ())):
            val = os.environ[var] if var in os.environ else None
            h.update(json.dumps(["env", var, val]).encode())
        for d in sorted(self.deps):
            if d in self.interface_deps:
                h.update(json.dumps(['uses', d, self.interface_deps[d][0]]).encode())
            else:
                h.update(("%s@%s" % (d, ctx.known.get(d, "?"))).encode())
        if self.size_min is not None:
            h.update(str(self.size_min).encode())
        return h.hexdigest()


class Ctx:
    """构建上下文: 路径、缓存状态、工具定位、节点索引"""

    def __init__(self, verbose=False, dry=False):
        self.verbose = verbose
        self.dry = dry
        self.known = {}            # node -> 指纹
        self.built = set()
        self.skipped = set()
        self.verified = set()      # 通过额外校验的节点
        self.warnings = []         # (节点, 未声明产物) —— 隐式输出检测
        self.times = {}            # node -> 秒
        self.lock = threading.Lock()
        self._load_state()

    # 路径
    def p(self, *parts):
        return os.path.join(ROOT, *parts)

    def exists(self, rel):
        return os.path.exists(self.p(rel))

    # 缓存状态
    def _load_state(self):
        try:
            with open(self.p(STATE_FILE), encoding="utf-8") as f:
                self.state = json.load(f)
            if not isinstance(self.state, dict) or not isinstance(self.state.get('nodes'), dict):
                self.state = {'nodes': {}}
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
        """缓存命中判定: 指纹一致 + 全部产物存在、尺寸达标、内容哈希与记录一致。"""
        rec = self.state.get("nodes", {}).get(node.name)
        if not isinstance(rec, dict) or rec.get("fp") != self.known.get(node.name):
            return False, "指纹变化"
        recorded = rec.get("outputs")
        if not isinstance(recorded, dict):
            recorded = {}
        for o in node.outputs:
            if not self.exists(o):
                return False, "产物缺失 " + o
            if node.size_min is not None and os.path.getsize(self.p(o)) < node.size_min:
                return False, "产物过小 " + o
            if o not in recorded:
                return False, "产物哈希未记录 " + o
            if file_fingerprint(self.p(o)) != recorded[o]:
                return False, "产物内容变化 " + o
        return True, "命中"

    def record(self, node):
        self.state.setdefault("nodes", {})[node.name] = {
            "fp": self.known.get(node.name),
            "outputs": {o: file_fingerprint(self.p(o)) for o in node.outputs},
            "time": self.times.get(node.name),
            "when": time.strftime("%Y-%m-%d %H:%M:%S"),
        }

    # 执行
    def run(self, argv, cwd=None, timeout=1800, capture=False, shell=False):
        """执行命令。capture=False → 直通输出(构建步骤想看进度)。"""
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


# 沙箱执行
def _run_sandboxed(node, ctx, argv):
    """在隔离沙箱内执行节点命令。

    返回 (rc, stdout, stderr, undeclared)。
    沙箱镜像**声明过的输入 + 工具白名单**，cwd 指向沙箱根，
    执行后把声明的产物拷回仓库，并报告"没声明却出现"的文件（隐式输出检测）。
    """
    from atcli_sandbox import Sandbox

    inputs = list(node.inputs)
    if node.cwd:
        # 节点在子目录里跑（如 atp）: 镜像该目录下的输入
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


# 依赖图
class Graph:
    """依赖图: 校验 + 拓扑序 + 目标闭包 + 并行调度"""

    def __init__(self, nodes):
        self.nodes = {}
        for n in nodes:
            if n.name in self.nodes:
                raise BuildError("节点重名: " + n.name)
            self.nodes[n.name] = n
        self._validate()

    # 校验
    def _validate(self):
        for n in self.nodes.values():
            for d in n.deps:
                if d not in self.nodes:
                    raise BuildError("节点 %s 依赖不存在的节点 %s" % (n.name, d))
            seen = set()
            for dep, spec in n.interface_deps.items():
                if dep not in n.deps or not isinstance(spec, tuple) or len(spec) != 2:
                    raise BuildError('节点 %s 的接口依赖声明无效: %s' % (n.name, dep))
                path, fn = spec
                if (not callable(fn) or path not in n.inputs or path in seen
                        or path not in self.nodes[dep].outputs):
                    raise BuildError('节点 %s 的接口须为上游唯一且已声明的输入: %s' % (n.name, path))
                seen.add(path)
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

    # 目标闭包
    def closure(self, targets):
        """目标及其全部传递依赖（保持稳定顺序）"""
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

    # 并行调度
    def build(self, targets, ctx, jobs=1, force=False):
        """按依赖顺序构建目标闭包；无依赖关系的节点可并行。

        返回 (ok, 报告字典)。任一节点失败即中止（不继续消费它的下游）。
        """
        order = self.closure(targets)
        pending = set(order)
        done, failed = set(), {}
        report = {"executed": [], "skipped": [], "failed": [], "verified": []}

        # 在上游目标完成后计算生成文件的摘要。

        while pending:
            ready = [n for n in order if n in pending
                     and all(d in done for d in self.nodes[n].deps)]
            if not ready:
                if failed:
                    break
                raise BuildError("调度死锁: " + ", ".join(sorted(pending)))
            # 只跑"就绪且依赖全部成功"的节点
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
            # 就绪 wave 的指纹现算（wave 内节点互不依赖，顺序无影响）
            for n in wave:
                ctx.known[n] = self.nodes[n].fingerprint(ctx)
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

    # 单节点执行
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
        if ctx.dry:
            _log("      [dry-run] " + " ".join(argv))
            return True, "dry-run"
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

    # 渲染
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
        """按依赖层级返回节点（用于文字版图渲染）"""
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
