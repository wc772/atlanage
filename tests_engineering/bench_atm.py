"""Compare identical workloads and validate answers. Timing is diagnostic, not a pass threshold."""
import argparse
from pathlib import Path
from statistics import median
import subprocess
import tempfile


ROOT = Path(__file__).resolve().parents[1]
CPU = """
F(x){
    如果(x<2){ 返回 x; };
    返回 F(x-1)+F(x-2);
};
开始(){
    设 t=微秒时间();
    设 a=F(29); 设 b=F(30); 设 c=F(31); 设 d=F(32);
    输出(a+b+c+d,微秒时间()-t);
};
"""
VECTOR = """
设 n=32768;
数组 a[n]; 数组 b[n]; 数组 dst[n];
循环(设 j=0;j<n;j++){ a[j]=j; b[j]=3; };
设 t=微秒时间();
循环(设 i=0;i<n;i++){ dst[i]=a[i]*b[i]; };
输出(dst[0]+dst[1]+dst[n-1],微秒时间()-t);
"""
HYBRID = """
预处理.ATM+(c:4;g:20)
开始(){
    设 n=131073;
    数组 a[n]; 数组 b[n];
    循环(设 j=0;j<n;j++){ a[j]=j-7; b[j]=3; };
    循环(设 k=0;k<5;k++){
        设 t=微秒时间();
        设 c=向量运算(a,b,"*");
        设 elapsed=微秒时间()-t;
        设 split=向量分配();
        设 errors=0;
        循环(设 i=0;i<n;i++){ 如果(c[i]!=(i-7)*3){ errors++; }; };
        输出(k,向量后端(),elapsed,split[0],split[1],split[2],split[3],errors);
    };
    向量释放();
};
"""


def hybrid(cc, root):
    src = root / "hybrid.at"
    src.write_text(HYBRID, encoding="utf8")
    subprocess.run([cc, "-exe", src], check=True, timeout=120)
    output = subprocess.check_output([src.with_suffix(".exe")], timeout=120).decode().splitlines()
    if len(output) != 5:
        raise AssertionError(output)
    for i, line in enumerate(output):
        row, backend, elapsed, cpu, gpu, jobs, kernel, errors = line.split()
        if int(row) != i or int(errors) or int(cpu) + int(gpu) != 131073:
            raise AssertionError(line)
        print("hybrid", i, backend, "elapsed_us", elapsed, "cpu", cpu, "gpu", gpu,
              "cpu_jobs", jobs, "kernel_us", kernel, flush=True)


def main(cc, repetitions, include_hybrid=False):
    with tempfile.TemporaryDirectory() as tmp:
        root = Path(tmp)
        for name, body, answer, flags in (
            ("recursive", CPU, 514229 + 832040 + 1346269 + 2178309, ("", "-ATM<4>")),
            ("vector", VECTOR, 98304, ("", "-ATM+", "-ATM+:g(90)")),
        ):
            src = root / f"{name}.at"
            for flag in flags:
                code = body
                if flag.startswith("-ATM+"):
                    code = body.replace("微秒时间()-t);", "微秒时间()-t,向量后端());")
                src.write_text(code, encoding="utf8")
                cmd = [cc, "-exe", src, "-A"]
                if flag:
                    cmd.append(flag)
                build = subprocess.run(cmd, capture_output=True, timeout=120)
                logs = build.stderr.decode("utf8", "replace")
                if build.returncode:
                    raise RuntimeError(logs[-2000:])
                plan = next((s for s in logs.splitlines() if "自动任务=" in s), "")
                times = []
                devices = set()
                for _ in range(repetitions):
                    row = subprocess.check_output([src.with_suffix(".exe")], timeout=90).split()
                    if int(row[0]) != answer:
                        raise AssertionError((name, flag, answer, row))
                    times.append(int(row[1]))
                    devices.add(row[2].decode() if len(row) == 3 else "CPU")
                print(name, flag or "serial", ",".join(sorted(devices)), "answer", answer,
                      "median_us", median(times), "samples", times, plan, flush=True)
        if include_hybrid:
            hybrid(cc, root)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("compiler", type=Path, nargs="?", default=ROOT / "release/atlanage-next/AT-V2.exe")
    parser.add_argument("--runs", type=int, default=3)
    parser.add_argument("--hybrid", action="store_true", help="measure five consecutive dispatches")
    args = parser.parse_args()
    if args.runs < 1:
        parser.error("--runs must be positive")
    main(args.compiler.resolve(strict=True), args.runs, args.hybrid)
