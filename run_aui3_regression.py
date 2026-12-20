"""AUI3 两套规格并行编译、逐例运行。每次运行使用新的输出目录。"""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import argparse
import shutil
import subprocess
import tempfile
import time

import run_aui3_spec_tests as spec
import run_aui3_v11_tests as v11
from 工具 import embed_font

ROOT = Path(spec.ROOT)


def call(args, timeout):
    p = subprocess.run(args, cwd=ROOT, capture_output=True, timeout=timeout)
    return p.returncode, (p.stdout + b"\n" + p.stderr).decode("utf-8", "replace")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--jobs", type=int, default=3)
    parser.add_argument("cases", nargs="*", help="可选的文件名前缀")
    args = parser.parse_args()
    cases = [(suite, Path(s)) for suite in (spec, v11) for s in suite.cases()
             if not args.cases or Path(s).name.startswith(tuple(args.cases))]
    if not cases or args.jobs < 1:
        parser.error("检查用例前缀或并行数")
    (ROOT / "temp").mkdir(exist_ok=True)
    out = Path(tempfile.mkdtemp(prefix="aui-regression-", dir=ROOT / "temp"))
    print(out, flush=True)
    shutil.copy2(ROOT / "atl_aui3_backends.dll", out)
    font = embed_font.ensure_subset()
    start = time.monotonic()

    def compile_case(case):
        suite, src = case
        exe = out / (src.parent.name + "-" + src.stem + ".exe")
        try:
            rc, log = call([suite.CC, "-exe", src.relative_to(ROOT), "atl_aui3.obj",
                            "-out=" + str(exe.relative_to(ROOT))], 360)
            if not rc and exe.is_file():
                embed_font.embed(str(exe), [(font, "Noto Sans SC")])
            return exe, rc, log
        except (OSError, subprocess.TimeoutExpired) as exc:
            return exe, -1, str(exc)

    failures = 0
    with ThreadPoolExecutor(args.jobs) as pool, (out / "结果.md").open("w", encoding="utf-8") as report:
        report.write("# AUI3 专项回归\n\n| 用例 | 结果 | 编译 | 运行 | 缺失断言 |\n|---|---|---|---|---|\n")
        for i, ((suite, src), (exe, rc, log)) in enumerate(zip(cases, pool.map(compile_case, cases)), 1):
            expected, errors, code, negative = suite.expected_of(src)
            run_rc = "—"
            missing = [s for s in negative if s not in log]
            if negative:
                ok = rc > 0 and not exe.exists() and not missing
            elif rc or not exe.exists():
                ok = False
            else:
                try:
                    run_rc, output = call([exe], 40)
                    log += output
                    missing = [s for s in expected + errors if s not in output]
                    ok = run_rc == code and not missing
                except (OSError, subprocess.TimeoutExpired) as exc:
                    ok = False
                    log += str(exc)
            failures += int(not ok)
            status = "PASS" if ok else "FAIL"
            exe.with_suffix(".log").write_text(log, encoding="utf-8")
            report.write(f"| [{src.parent.name}/{src.name}]({exe.stem}.log) | {status} | {rc} | {run_rc} | {', '.join(missing)} |\n")
            report.flush()
            print(f"{i}/{len(cases)} {status} {src.name} {time.monotonic()-start:.0f}s", flush=True)
        report.write(f"\n通过 {len(cases)-failures}/{len(cases)}，失败 {failures}。\n")
    return int(bool(failures))


if __name__ == "__main__":
    raise SystemExit(main())
