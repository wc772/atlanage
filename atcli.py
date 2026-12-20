#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""ATCLI 构建命令

用法:
  atcli build [目标...]     增量构建（默认目标: AT-V2.exe）
  atcli check               完整验收 = 构建 + 运行时校验 + 收敛校验 + 两套测试
  atcli test [tests|errtests|all]
  atcli graph               打印依赖图（文字树 / --dot 输出 graphviz）
  atcli status              显示每个节点的缓存状态与产物尺寸
  atcli explain <目标>      显示重建原因
  atcli clean [--all]       清理缓存（--all 连产物一起）
  atcli discover [入口]     显示依赖自动发现结果（扫 `引用.文件`/`引用.模块导入`）
  atcli verify-repro [目标] 可重现性校验：干净沙箱跑两次，产物应逐字节一致
  atcli list                列出全部目标

全局开关:
  -j/--jobs N    并行度（默认 1；无依赖关系的节点可并行）
  -f/--force     忽略缓存，强制重建
  -v/--verbose   打印每条底层命令
  -n/--dry-run   只显示会执行什么，不真的执行
"""
import os
import sys
import time

sys.stdout.reconfigure(encoding="utf-8")
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))

import atcli_project as proj
from atcli_engine import CACHE_DIR, ROOT, STATE_FILE, BuildError, Ctx, Graph


# 渲染
def _human(n):
    for unit in ("B", "KB", "MB"):
        if n < 1024 or unit == "MB":
            return ("%.0f %s" % (n, unit)) if unit == "B" else ("%.1f %s" % (n, unit))
        n /= 1024.0


def _size(rel):
    p = os.path.join(ROOT, rel)
    return os.path.getsize(p) if os.path.exists(p) else None


def cmd_graph(g, args):
    if "--dot" in args:
        print(g.to_dot())
        return 0
    print("依赖图（→ 表示依赖；缩进表示层级）")
    print("=" * 68)
    for lvl in sorted(g.levels()):
        for name in g.levels()[lvl]:
            n = g.nodes[name]
            pad = "  " * lvl
            dep = (" ← " + ", ".join(sorted(n.deps))) if n.deps else ""
            print("%s%-14s %s%s" % (pad, name, n.desc or "", dep))
    print("=" * 68)
    print("节点 %d 个；atcli build 默认目标: %s；完整验收: atcli check"
          % (len(g.nodes), proj.DEFAULT_TARGET))
    return 0


def cmd_list(g, args):
    print("%-14s %-10s %-12s %s" % ("目标", "类型", "产物", "说明"))
    print("-" * 78)
    for name, n in g.nodes.items():
        kind = "校验" if n.cmd is None else ("动作" if n.always else "构建")
        out = n.outputs[0] if n.outputs else "-"
        print("%-14s %-10s %-12s %s" % (name, kind, out, n.desc or ""))
    return 0


def cmd_status(g, ctx, args):
    print("ATCLI 状态   缓存: %s" % os.path.join(ROOT, STATE_FILE))
    print("%-14s %-10s %-10s %-12s %s" % ("目标", "状态", "耗时", "产物尺寸", "说明"))
    print("-" * 84)
    fresh = stale = absent = 0
    for name, n in g.nodes.items():
        ctx.known[name] = n.fingerprint(ctx)
        if n.side_effect or n.always:
            state = "每次执行"
        else:
            ok, why = ctx.cached_ok(n)
            state = "最新" if ok else ("缺产物" if "缺失" in why or "过小" in why else "待重建")
        rec = ctx.state.get("nodes", {}).get(name, {})
        t = rec.get("time")
        tstr = "%.1fs" % t if isinstance(t, (int, float)) else "-"
        sz = _size(n.outputs[0]) if n.outputs else None
        szs = _human(sz) if sz is not None else "-"
        print("%-14s %-10s %-10s %-12s %s" % (name, state, tstr, szs, n.desc or ""))
        if state == "最新":
            fresh += 1
        elif state == "每次执行":
            pass
        elif state == "待重建":
            stale += 1
        else:
            absent += 1
    print("-" * 84)
    print("最新 %d / 待重建 %d / 缺产物 %d" % (fresh, stale, absent))
    return 0


def cmd_explain(g, ctx, args):
    if not args:
        print("用法: atcli explain <目标>"); return 2
    t = args[0]
    if t not in g.nodes:
        print("未知目标: %s" % t); return 2
    n = g.nodes[t]
    ctx.known[t] = n.fingerprint(ctx)
    print("目标 %s — %s" % (t, n.desc or ""))
    print("-" * 60)
    print("依赖      : %s" % (", ".join(sorted(n.deps)) or "(无)"))
    print("输入      : %s" % (", ".join(n.inputs) or "(无)"))
    print("产物      : %s" % (", ".join(n.outputs) or "(无)"))
    if n.size_min is not None:
        print("尺寸门槛  : >= %s" % _human(n.size_min))
    if n.verify:
        print("额外校验  : 有")
    rec = ctx.state.get("nodes", {}).get(t)
    if not rec:
        print("结论      : 从未构建过 → 会执行")
        return 0
    if n.always:
        print("结论      : 该节点为 always → 每次都执行")
        return 0
    if n.side_effect:
        print("结论      : 该节点有副作用 → 每次都执行")
        return 0
    if rec.get("fp") != ctx.known[t]:
        print("结论      : 指纹已变化 → 会重建")
        print("            上次记录 %s" % str(rec.get("fp"))[:16])
        print("            本次计算 %s" % str(ctx.known[t])[:16])
        # 指出是谁变了
        for f in n.inputs:
            if os.path.exists(os.path.join(ROOT, f)):
                print("            输入 %s 当前指纹 %s" % (f, ctx.known and ""))
        return 0
    for o in n.outputs:
        if not os.path.exists(os.path.join(ROOT, o)):
            print("结论      : 产物缺失 %s → 会重建" % o)
            return 0
        if n.size_min is not None and os.path.getsize(os.path.join(ROOT, o)) < n.size_min:
            print("结论      : 产物过小 %s → 会重建" % o)
            return 0
    print("结论      : 缓存命中 → 跳过（用 -f 强制重建）")
    return 0


def cmd_clean(g, ctx, args):
    all_ = "--all" in args
    cd = os.path.join(ROOT, CACHE_DIR)
    if os.path.isdir(cd):
        import shutil
        shutil.rmtree(cd, ignore_errors=True)
        print("已删除缓存目录 %s" % CACHE_DIR)
    if all_:
        for n in g.nodes.values():
            for o in n.outputs:
                p = os.path.join(ROOT, o)
                if os.path.exists(p) and o.startswith(CACHE_DIR) is False:
                    try:
                        os.remove(p)
                        print("已删除产物 %s" % o)
                    except OSError:
                        pass
    else:
        print("（产物保留；加 --all 连产物一起删）")
    return 0


# 构建
def do_build(g, ctx, targets, label, opts):
    t0 = time.time()
    print("ATCLI %s   目标: %s   并行度: %d%s"
          % (label, ", ".join(targets), opts["jobs"], "  [dry-run]" if ctx.dry else ""))
    print("-" * 68)
    try:
        ok, rep = g.build(targets, ctx, jobs=opts["jobs"], force=opts["force"])
    except BuildError as e:
        print("!! 依赖图错误: %s" % e)
        return 1
    if not ctx.dry:
        ctx.save_state()
    dt = time.time() - t0
    print("-" * 68)
    for name in rep["executed"]:
        t = ctx.times.get(name)
        print("  执行  %-14s %s" % (name, ("%.1fs" % t) if t else ""))
    for name in rep["skipped"]:
        print("  跳过  %-14s 缓存命中" % name)
    for name in rep["verified"]:
        print("  校验  %-14s 通过" % name)
    if rep["failed"]:
        for name, why in rep["failed"]:
            print("  失败  %-14s %s" % (name, why))
        print("=" * 68)
        print(">>> 构建失败（%d 个节点）  耗时 %.1fs <<<" % (len(rep["failed"]), dt))
        return 1
    if ctx.warnings:
        print("-" * 68)
        print("  隐式输出检测（沙箱发现未声明文件，建议补进该节点 outputs）:")
        for name, f in ctx.warnings:
            print("    ⚠ %-14s %s" % (name, f))
    print("=" * 68)
    print(">>> 构建成功  执行 %d / 跳过 %d / 校验 %d  耗时 %.1fs <<<"
          % (len(rep["executed"]), len(rep["skipped"]), len(rep["verified"]), dt))
    return 0


def cmd_verify_repro(g, ctx, args):
    """可重现性校验: 同一命令在干净沙箱跑两次，产物应逐字节一致"""
    from atcli_sandbox import repro_check

    targets = args or ["cc.asm", "rt.asm"]
    print("ATCLI verify-repro   可重现性校验（每目标在干净沙箱执行两次并比对产物哈希）")
    print("-" * 68)
    bad = 0
    for name in targets:
        if name not in g.nodes:
            print("  跳过  %-14s 未知目标" % name)
            bad += 1
            continue
        n = g.nodes[name]
        if n.cmd is None:
            print("  跳过  %-14s 无命令（校验类节点）" % name)
            continue
        argv = n.cmd(ctx)
        t0 = time.time()
        ok, why = repro_check(name, argv, n.inputs, n.outputs)
        print("  %s %-14s %.1fs  %s" % ("✓" if ok else "✗", name, time.time() - t0, why))
        if not ok:
            bad += 1
    print("=" * 68)
    if bad:
        print(">>> 可重现性校验失败 %d 项 <<<" % bad)
        return 1
    print(">>> 可重现性校验通过 <<<")
    return 0


def cmd_discover(g, ctx, args):
    """显示自动发现的依赖（对照图里声明的输入）"""
    import atcli_discover

    entry = args[0] if args else proj.CC_ENTRY
    r = atcli_discover.discover(entry)
    print("依赖自动发现   入口: %s" % entry)
    print("-" * 68)
    print("输入 %d 个:" % len(r["inputs"]))
    for f in r["inputs"]:
        tag = ""
        if f in r["modules"]:
            tag = "   [模块导入 ← %s]" % ",".join(sorted(set(r["modules"][f])))
        print("   %s%s" % (f, tag))
    if r["ranges"]:
        print("行范围展开（片段内的引用不再递归，与编译器语义一致）:")
        for (s, d), rg in sorted(r["ranges"].items()):
            print("   %s → %s [%d~%d]" % (s, d, rg[0], rg[1]))
    if r["missing"]:
        print("未找到的引用（编译期会报错；错误用例里属预期）:")
        for s, d in r["missing"]:
            print("   %s → %s" % (s, d))
    if r["cycles"]:
        print("循环引用（编译器会拒绝）:")
        for c in r["cycles"]:
            print("   " + " -> ".join(c))
    return 0


def main(argv):
    args = argv[1:]
    opts = {"jobs": 1, "force": False, "verbose": False, "dry": False}
    rest = []
    i = 0
    while i < len(args):
        a = args[i]
        if a in ("-j", "--jobs"):
            i += 1
            opts["jobs"] = int(args[i]) if i < len(args) else 1
        elif a == "--force" or a == "-f":
            opts["force"] = True
        elif a == "--verbose" or a == "-v":
            opts["verbose"] = True
        elif a in ("--dry-run", "-n"):
            opts["dry"] = True
        elif a in ("-h", "--help"):
            rest.insert(0, "help")
        else:
            rest.append(a)
        i += 1

    cmd = rest[0] if rest else "build"
    targs = rest[1:]

    if cmd == "help":
        print(__doc__)
        return 0

    nodes = proj.make_graph()
    try:
        g = Graph(nodes)
    except BuildError as e:
        print("!! 依赖图错误: %s" % e)
        return 1

    ctx = Ctx(verbose=opts["verbose"], dry=opts["dry"])
    ctx.jobs_label = opts["jobs"]

    if cmd == "graph":
        return cmd_graph(g, targs)
    if cmd == "list":
        return cmd_list(g, targs)
    if cmd == "status":
        return cmd_status(g, ctx, targs)
    if cmd == "explain":
        return cmd_explain(g, ctx, targs)
    if cmd == "clean":
        return cmd_clean(g, ctx, targs)
    if cmd == "verify-repro":
        return cmd_verify_repro(g, ctx, targs)
    if cmd == "discover":
        return cmd_discover(g, ctx, targs)
    if cmd == "test":
        which = targs[0] if targs else "all"
        targets = proj.TEST_TARGETS if which == "all" else [which]
        return do_build(g, ctx, targets, "test", opts)
    if cmd == "check":
        return do_build(g, ctx, [proj.ALL_TARGET], "check", opts)
    if cmd == "build":
        targets = targs or [proj.DEFAULT_TARGET]
        return do_build(g, ctx, targets, "build", opts)
    print("未知子命令: %s\n" % cmd)
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
