"""AUI3 headless CPU 渲染基准。

用法：python bench_aui3.py [帧数] [控件数]
默认：300 帧、100 控件、320x240；输出 JSON + 人类可读行。
"""
import json
import os
import re
import subprocess
import sys

ROOT = os.path.dirname(os.path.abspath(__file__))
TMP = os.path.join(ROOT, "_T2")
SRC = os.path.join(TMP, "bench_aui3.at")
EXE = os.path.join(TMP, "bench_aui3.exe")
CC = os.path.join(ROOT, "AT-V2.exe")
OBJ = os.path.join(ROOT, "atl_aui3.obj")


def main() -> int:
    frames = int(sys.argv[1]) if len(sys.argv) > 1 else 300
    controls = int(sys.argv[2]) if len(sys.argv) > 2 else 100
    vw = int(sys.argv[3]) if len(sys.argv) > 3 else 320
    vh = int(sys.argv[4]) if len(sys.argv) > 4 else 240
    os.makedirs(TMP, exist_ok=True)
    source = f'''引用.文件("../标准库/AUI3/入口.at");
图形.无头(真);
图形.层(1);
设 窗口 = 0;
图形.创建({vw}x{vh}){{
    窗口 = 获取.ID();
    窗.填充(黑, 100);
    设 i = 0;
    循环(i < {controls}){{
        按钮(红, 100, 20x10, (i % 20) * 15, (i / 20) * 20, "");
        i = i + 1;
    }};
}};
设 t0 = 毫秒时间();
窗.运行({frames});
设 t1 = 毫秒时间();
打印("帧数={frames}");
打印("控件={controls}");
打印("尺寸={vw}x{vh}");
打印("总毫秒=" + (t1 - t0));
打印("帧每秒=" + ({frames} * 1000 / (t1 - t0 + 1)));
'''
    with open(SRC, "w", encoding="utf-8", newline="\n") as f:
        f.write(source)
    cp = subprocess.run([CC, "-exe", os.path.relpath(SRC, ROOT), os.path.relpath(OBJ, ROOT)],
                        cwd=ROOT, capture_output=True, text=True, encoding="utf-8",
                        errors="replace", timeout=180)
    if cp.returncode != 0 or not os.path.exists(EXE):
        sys.stderr.write((cp.stdout or "")[-2000:] + (cp.stderr or "")[-2000:])
        return 1
    rp = subprocess.run([EXE], cwd=ROOT, capture_output=True, text=True,
                        encoding="utf-8", errors="replace", timeout=180)
    if rp.returncode != 0:
        sys.stderr.write((rp.stdout or "") + (rp.stderr or ""))
        return 1
    print(rp.stdout.rstrip())
    m = re.search(r"帧每秒=([0-9.]+)", rp.stdout)
    ms = re.search(r"总毫秒=([0-9]+)", rp.stdout)
    result = {"frames": frames, "controls": controls, "width": vw, "height": vh,
              "ms": int(ms.group(1)) if ms else None,
              "fps": float(m.group(1)) if m else None}
    out = os.path.join(TMP, "bench_aui3.json")
    with open(out, "w", encoding="utf-8") as f:
        json.dump(result, f, ensure_ascii=False, indent=2)
    print("JSON:", out)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
