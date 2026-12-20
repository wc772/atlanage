"""Run with python tests_engineering/loop_syntax.py <compiler.exe>."""
from pathlib import Path
import subprocess
import sys
import tempfile


CASES = [
    ("设 i=3; 假如(i>0){ i--; } 输出(i);", "0"),
    ("设 i=0,j=0,n=0; 循环(i=0;i<3;i++){ 循环(j=0;j<4;j++){ 如果(j==1) 继续; 如果(j==3) 跳出; n++; } } 输出(n);", "6"),
    ("开始(){ 设 n=0; 循环(设 i=0;i<5;i++){ 如果(i==1) 继续; n+=i; } 输出(n); }", "9"),
    ("设 i=0; 循环(i=0;i<6;i+=2){} 输出(i);", "6"),
    ("设 i=0; 循环(i=3;i>0;i=i-1){} 输出(i);", "0"),
    ("设 i=0,s=0; 循环(i=0;i<6;i++){ 如果(i%2==0) 继续; s+=i; } 输出(s);", "9"),
    ("设 i=0; 循环(i=0;i<5;){ i++; } 输出(i);", "5"),
    ("设 i=0; 循环(i=0,i<5,i++){ 如果(i==3) 跳出; } 输出(i);", "3"),
    ("设 i=0; 假如(i<5){ i++; 如果(i<3) 继续; 跳出; } 输出(i);", "3"),
    ("设 i=0; 若{ i++; 继续; }; 假如(i<3); 输出(i);", "3"),
    ("设 i=0; 若{ i++; }假如(假); 输出(i);", "1"),
    ("有 n=2; 判断(n+1){ 是 3: 输出(7); 跳出; 不是: 输出(8); 跳出; }", "7"),
    ("预处理.有 n 7\n加(a){ 返回 a+1; } 开始(){ 输出(加(n)); }", "8"),
    ("预处理.入口 运行()\n开始(){ 输出(1); } 运行(){ 输出(2); }", "2"),
]
INVALID = ["循环(假){}", "循环{}", "重复(3){}", "执行{}直到(真);",
           "假如(假){ 结束; }", "有 x=1; x=2;", "固定 n=3;", "有 x=1; x++;",
           "开始(){ 有 x=1; x--; }", "循环(设 x:[1,2]){}"]


def main(compiler):
    with tempfile.TemporaryDirectory(dir=".") as folder:
        failures = []
        for index, (text, expected) in enumerate(CASES + [(x, None) for x in INVALID]):
            src = Path(folder) / f"case{index}.at"
            src.write_text(text, encoding="utf-8")
            try:
                build = subprocess.run([compiler, "-exe", str(src)], timeout=15,
                                       capture_output=True)
                if expected is None and build.returncode == 1 and not src.with_suffix(".exe").exists():
                    continue
                if build.returncode or expected is None:
                    failures.append((index, build.returncode, build.stderr.decode("utf8", "replace")))
                    continue
                run = subprocess.run([str(src.with_suffix(".exe"))], capture_output=True, timeout=3)
                if run.returncode or run.stdout.strip() != expected.encode():
                    failures.append((index, run.returncode, run.stdout, run.stderr))
            except (OSError, subprocess.TimeoutExpired) as error:
                failures.append((index, str(error)))
        for failure in failures:
            print(failure)
        print(f"{len(CASES)+len(INVALID)-len(failures)}/{len(CASES)+len(INVALID)}")
        return bool(failures)


if __name__ == "__main__":
    sys.exit(main(str(Path(sys.argv[1]).resolve())))
