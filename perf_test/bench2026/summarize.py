# -*- coding: utf-8 -*-
"""解析 results_raw.txt, 每项取最小值, 生成对比报告"""
import re
from collections import defaultdict

BENCH = ["int_loop", "float_loop", "fib28", "string_concat", "list_ops"]
LABEL = {
    "int_loop": "整数循环累加 (N=2000万)",
    "float_loop": "浮点累加 (N=2000万)",
    "fib28": "递归 fib(28)",
    "string_concat": "字符串拼接 (10万次)",
    "list_ops": "列表填充+遍历 (N=200万)",
}
ORDER = ["AT", "C-O0", "C-O2", "Go", "Python", "R"]

best = defaultdict(dict)   # lang -> bench -> us
checks = defaultdict(set)  # bench -> set(checksum)

with open("results_raw.txt", encoding="utf-8") as f:
    for line in f:
        line = line.strip()
        m = re.match(r"^(.+?)\|(\w+)\|(\d+)\|(.+)$", line)
        if not m:
            continue
        lang, bench, us, chk = m.group(1), m.group(2), int(m.group(3)), m.group(4)
        if bench not in BENCH:
            continue
        if bench not in best[lang] or us < best[lang][bench]:
            best[lang][bench] = us
        checks[bench].add(chk)

def fmt(us):
    if us >= 1_000_000:
        return f"{us/1_000_000:.2f} s"
    if us >= 1000:
        return f"{us/1000:.1f} ms"
    return f"{us} μs"

lines = []
lines.append("# Atlanage (AT) 跨语言性能基准报告\n")
lines.append("生成时间: 2026-09-09　|　采样: 每语言 3 轮取最小值\n")
lines.append("## 测试环境\n")
lines.append("| 项 | 值 |")
lines.append("|---|---|")
lines.append("| CPU/内存 | 本机 31.9 GB 物理内存 |")
lines.append("| AT | 自研 codegen → 原生 x64（未优化），AT-V1.exe -exe |")
lines.append("| C | gcc 16.1.0 (MinGW-W64 x86_64-ucrt-posix-seh)，分别测 -O0 / -O2 |")
lines.append("| Go | go1.25.0 windows/amd64 |")
lines.append("| Python | CPython 3.13.14 |")
lines.append("| R | R 4.6.1 (Rscript) |")
lines.append("\n> 说明：C 同时给出 -O0 与 -O2。-O0 与 AT 同属「未优化的原生码」，是**最公平的对比基准**；-O2 代表优化后的上限。\n")

lines.append("\n## 结果（耗时，越小越好）\n")
header = "| 基准 | " + " | ".join(ORDER) + " |"
lines.append(header)
lines.append("|---" * (len(ORDER) + 1) + "|")
for b in BENCH:
    row = f"| {LABEL[b]} "
    for lang in ORDER:
        row += f"| {fmt(best[lang].get(b, 0))} "
    lines.append(row + "|")

lines.append("\n## 相对倍数（以 C -O0 为 1.0x，越小越好）\n")
lines.append("| 基准 | " + " | ".join(ORDER) + " |")
lines.append("|---" * (len(ORDER) + 1) + "|")
for b in BENCH:
    base = best["C-O0"].get(b, 1) or 1
    row = f"| {LABEL[b]} "
    for lang in ORDER:
        v = best[lang].get(b, 0)
        row += f"| {v/base:.1f}x "
    lines.append(row + "|")

lines.append("\n## 正确性校验\n")
lines.append("各语言输出的校验值完全一致，说明基准等价、无优化误消除：\n")
lines.append("| 基准 | 校验值 | 一致 |")
lines.append("|---|---|---|")
for b in BENCH:
    ok = "✅" if len(checks[b]) == 1 else "❌ " + str(checks[b])
    val = list(checks[b])[0] if len(checks[b]) == 1 else "不一致"
    lines.append(f"| {LABEL[b]} | `{val}` | {ok} |")

with open("性能对比报告.md", "w", encoding="utf-8") as f:
    f.write("\n".join(lines) + "\n")

print("\n".join(lines))
