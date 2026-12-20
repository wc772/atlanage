#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""从入口递归解析文件引用，记录源码依赖和缺失文件。"""
import os
import re

ROOT = os.path.dirname(os.path.abspath(__file__))
REF_MARK = "引用.文件("
MOD_MARK = "引用.模块导入("


def _dir_of(rel):
    d = os.path.dirname(rel)
    return d + "/" if d else ""


def _join(base_dir, path):
    if os.path.isabs(path):
        return os.path.normpath(path).replace("\\", "/")
    return os.path.normpath(os.path.join(base_dir, path)).replace("\\", "/")


def _read(rel):
    p = rel if os.path.isabs(rel) else os.path.join(ROOT, rel)
    try:
        with open(p, encoding="utf-8") as f:
            return f.read()
    except (OSError, UnicodeDecodeError):
        return ""


def _direct_refs(text):
    """返回 [(kind, path, rng)]；kind ∈ {file, module}"""
    out = []
    lines = text.split("\n")
    for ln in lines:
        s = ln.lstrip()
        for mark, kind in ((REF_MARK, "file"), ("导入.文件(", "file"), (MOD_MARK, "module")):
            if not s.startswith(mark):
                continue
            rest = s[len(mark):]
            # 路径: 引号或裸
            m = re.match(r'\s*(["\'])(.*?)\1', rest)
            if m:
                path, rest2 = m.group(2), rest[m.end():]
            else:
                m = re.match(r"\s*([^\[\s\)]+)", rest)
                if not m:
                    continue
                path, rest2 = m.group(1), rest[m.end():]
            rng = None
            mr = re.match(r"\s*\[(\d+)(?:~(\d+))?\]", rest2)
            if mr:
                rng = (int(mr.group(1)), int(mr.group(2) or mr.group(1)))
            out.append((kind, path, rng))
    return out


def discover(entry, max_depth=64):
    """递归展开入口文件的源码依赖。

    返回 dict: {
      'inputs':   排序后的相对路径列表（真实输入集）,
      'edges':    {from: [to, ...]},
      'modules':  模块导入目标（另起路径）,
      'ranges':   {(src, dst): (a, b)}  行范围展开,
      'missing':  找不到的引用,
      'cycles':   检测到的环,
    }
    """
    entry = entry.replace("\\", "/")
    inputs, edges, modules, ranges, missing, cycles = set(), {}, {}, {}, [], []
    stack = []

    def walk(rel, depth):
        rel = rel.replace("\\", "/")
        if depth > max_depth:
            return
        if rel in stack:
            cycles.append(stack[stack.index(rel):] + [rel])
            return
        stack.append(rel)
        text = _read(rel)
        base = _dir_of(rel)
        for kind, path, rng in _direct_refs(text):
            dst = _join(base, path)
            if not os.path.exists(os.path.join(ROOT, dst)):
                missing.append((rel, dst))
                continue
            if kind == "module":
                if dst not in modules:
                    modules[dst] = [rel]
                else:
                    modules[dst].append(rel)
                edges.setdefault(rel, []).append(dst)
                inputs.add(dst)
                walk(dst, depth + 1)      # 模块本身可能还有自己的引用
                continue
            edges.setdefault(rel, []).append(dst)
            inputs.add(dst)
            if rng:
                ranges[(rel, dst)] = rng
                # 编译器对片段内容不递归展开引用 → 不再深入
                continue
            walk(dst, depth + 1)
        stack.pop()

    inputs.add(entry)
    walk(entry, 0)
    return {
        "inputs": sorted(inputs),
        "edges": edges,
        "modules": modules,
        "ranges": ranges,
        "missing": missing,
        "cycles": cycles,
    }


def expand(entry):
    """只要输入集（供 atcli_project 使用）"""
    return discover(entry)["inputs"]


if __name__ == "__main__":
    import sys
    sys.stdout.reconfigure(encoding="utf-8")
    tgt = sys.argv[1] if len(sys.argv) > 1 else "self-hosted/atlv1.at"
    r = discover(tgt)
    print("入口: %s" % tgt)
    print("输入 %d 个:" % len(r["inputs"]))
    for f in r["inputs"]:
        mark = ""
        if f in r["modules"]:
            mark = "  [模块导入, 被 %s 引用]" % ",".join(sorted(set(r["modules"][f])))
        print("   %s%s" % (f, mark))
    if r["ranges"]:
        print("行范围展开:")
        for (s, d), rg in sorted(r["ranges"].items()):
            print("   %s → %s [%d~%d]" % (s, d, rg[0], rg[1]))
    if r["missing"]:
        print("!! 找不到的引用:")
        for s, d in r["missing"]:
            print("   %s → %s" % (s, d))
    if r["cycles"]:
        print("!! 循环引用:")
        for c in r["cycles"]:
            print("   " + " -> ".join(c))
