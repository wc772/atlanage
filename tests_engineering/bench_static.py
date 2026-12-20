"""Compare the same checked/inferred numeric loops with one or more compiler builds."""
import argparse
from pathlib import Path
import statistics
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
SOURCE = """benchInt(){
    INTEGER s=0;
    设 t=微秒时间();
    循环(设 i=0;i<2000000;i++){ s=s+(i&15); };
    设 elapsed=微秒时间()-t;
    输出(s,elapsed);
};
benchFloat(){
    FLOAT x=0.0;
    设 t=微秒时间();
    循环(设 i=0;i<500000;i++){ x=x+0.5; };
    设 elapsed=微秒时间()-t;
    输出(x,elapsed);
};
开始(){ benchInt(); benchFloat(); };
"""


def run(compilers, runs):
    with tempfile.TemporaryDirectory() as folder:
        programs = []
        for i, compiler in enumerate(compilers):
            for label, integer, real in (("inferred", "设", "设"), ("static", "整数", "浮点数")):
                src = Path(folder) / f"bench_{i}_{label}.at"
                src.write_text(SOURCE.replace("INTEGER", integer).replace("FLOAT", real), encoding="utf8")
                subprocess.run([compiler.resolve(strict=True), "-exe", src], check=True, timeout=90)
                programs.append((compiler, label, src.with_suffix(".exe"), [], []))
        for i in range(runs + 1):
            for compiler, label, exe, ints, floats in (programs if i % 2 else programs[::-1]):
                row = subprocess.check_output([exe], timeout=30).split()
                if len(row) != 4 or int(row[0]) != 15000000 or float(row[2]) != 250000.0:
                    raise AssertionError((compiler, label, row))
                if i:
                    ints.append(int(row[1]))
                    floats.append(int(row[3]))
        for compiler, label, _, ints, floats in programs:
            print(compiler, label, "int_us", statistics.median(ints), "float_us", statistics.median(floats))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("compilers", type=Path, nargs="*", default=[ROOT / "release/atlanage-next/AT-V2.exe"])
    parser.add_argument("--runs", type=int, default=12)
    args = parser.parse_args()
    if args.runs < 1:
        parser.error("--runs must be positive")
    run(args.compilers, args.runs)
