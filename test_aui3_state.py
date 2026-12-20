"""AUI3 开发期状态保留冒烟：A 运行 35 帧写窗口状态，B 从同一 AUI3_STATE 启动恢复几何。"""
from __future__ import annotations

import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.abspath(__file__))
TMP = os.path.join(ROOT, "_T2")
CC = os.path.join(ROOT, "AT-V2.exe")
OBJ = os.path.join(ROOT, "atl_aui3.obj")
STATE = os.path.join(TMP, "state_restore_test.txt")

A = '''引用.文件("../标准库/AUI3/入口.at");
图形.无头(真);
图形.层(1);
设 窗口 = 0;
设 框 = 空;
图形.创建(64x48){
    窗口 = 获取.ID();
    图形.位置(123, 45);
    框 = 输入框.名字("", "状态文本", 16, 2, 2, 40, 0){};
};
窗.运行(35);
'''
B = '''引用.文件("../标准库/AUI3/入口.at");
图形.无头(真);
图形.层(1);
设 窗口 = 0;
设 框 = 空;
图形.创建(64x48){
    窗口 = 获取.ID();
    框 = 输入框.名字("", "", 16, 2, 2, 40, 0){};
};
窗.激活(窗口);
窗.运行(1);
打印(图形.窗口信息());
打印("控件文本=" + 框.文本);
'''


def build(path: str) -> str:
    exe = os.path.splitext(path)[0] + ".exe"
    cp = subprocess.run([CC, "-exe", os.path.relpath(path, ROOT), os.path.relpath(OBJ, ROOT)],
                        cwd=ROOT, capture_output=True, text=True, encoding="utf-8",
                        errors="replace", timeout=180)
    if cp.returncode != 0 or not os.path.exists(exe):
        raise RuntimeError((cp.stdout or "") + (cp.stderr or ""))
    return exe


def main() -> int:
    os.makedirs(TMP, exist_ok=True)
    if os.path.exists(STATE):
        os.remove(STATE)
    pa = os.path.join(TMP, "state_restore_a.at")
    pb = os.path.join(TMP, "state_restore_b.at")
    for p, text in ((pa, A), (pb, B)):
        with open(p, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
    ea = build(pa)
    eb = build(pb)
    env = dict(os.environ)
    env["AUI3_STATE"] = STATE
    ra = subprocess.run([ea], cwd=ROOT, env=env, capture_output=True, text=True,
                        encoding="utf-8", errors="replace", timeout=60)
    if ra.returncode != 0 or not os.path.exists(STATE):
        print("A 失败", ra.stdout, ra.stderr)
        return 1
    rb = subprocess.run([eb], cwd=ROOT, env=env, capture_output=True, text=True,
                        encoding="utf-8", errors="replace", timeout=60)
    text = (rb.stdout or "") + (rb.stderr or "")
    ok = "pos=123,45" in text and "控件文本=状态文本" in text
    print(text.strip())
    print("AUI3_STATE_RESTORE", "OK" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
