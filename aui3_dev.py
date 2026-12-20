"""监视 AUI3 项目并自动重建。

用法：
    python aui3_dev.py 示例/AUI3/01_按钮窗口.at

行为：
- 用 AT-V2.exe 编译源文件到 exe；
- 启动 exe，设置 AUI3_STATE=开发状态文件（窗口几何/四态跨重启保留）；
- 监听源文件与 AUI3 标准库 mtime，变化后重新编译并重启；
- 发布版不启用；不做进程内模块替换（规格 §9.3 的“外部构建”路线）。

限制：控件树/控件值尚未序列化，只保留窗口级状态；进程被强杀时不会保存。
"""
from __future__ import annotations

import os
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.abspath(__file__))
CC = os.path.join(ROOT, "AT-V2.exe")
OBJ = os.path.join(ROOT, "atl_aui3.obj")
STATE = os.path.join(ROOT, "_T2", "aui3_dev_state.txt")
WATCH_DIRS = [os.path.join(ROOT, "标准库", "AUI3")]


def stamp(source: str) -> float:
    paths = [source]
    for d in WATCH_DIRS:
        for base, _dirs, files in os.walk(d):
            paths.extend(os.path.join(base, f) for f in files if f.endswith(".at"))
    return max((os.path.getmtime(p) for p in paths if os.path.exists(p)), default=0.0)


def build(source: str) -> int:
    cp = subprocess.run([CC, "-exe", os.path.relpath(source, ROOT), os.path.relpath(OBJ, ROOT)],
                        cwd=ROOT, capture_output=True, text=True, encoding="utf-8",
                        errors="replace", timeout=300)
    if cp.returncode != 0 or not os.path.exists(os.path.splitext(os.path.abspath(source))[0] + ".exe"):
        sys.stderr.write((cp.stdout or "")[-2000:] + (cp.stderr or "")[-2000:])
        return 1
    return 0


def start(source: str):
    exe = os.path.splitext(os.path.abspath(source))[0] + ".exe"
    env = dict(os.environ)
    env["AUI3_STATE"] = STATE
    return subprocess.Popen([exe], cwd=ROOT, env=env)


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    source = os.path.abspath(sys.argv[1])
    if not os.path.exists(source):
        print("源文件不存在:", source)
        return 2
    os.makedirs(os.path.join(ROOT, "_T2"), exist_ok=True)
    if build(source) != 0:
        return 1
    child = start(source)
    last = stamp(source)
    print(f"[aui3_dev] 已启动，监听 {source}（Ctrl+C 退出）")
    try:
        while True:
            time.sleep(0.5)
            now = stamp(source)
            if now <= last:
                if child.poll() is not None:
                    print("[aui3_dev] 进程已退出，停止监听")
                    return 0
                continue
            last = now
            print("[aui3_dev] 检测到变更，重新编译…")
            try:
                child.terminate()
                child.wait(timeout=5)
            except Exception:
                pass
            if build(source) != 0:
                print("[aui3_dev] 编译失败；修复后继续监听")
                continue
            child = start(source)
            print("[aui3_dev] 已重启")
    except KeyboardInterrupt:
        try:
            child.terminate()
        except Exception:
            pass
        return 0


if __name__ == "__main__":
    raise SystemExit(main())
