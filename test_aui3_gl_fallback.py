#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""检查 OpenGL 后端不可用时的回退行为。"""
from __future__ import annotations

import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.abspath(__file__))
TMP = os.path.join(ROOT, "_T2", "gl_fallback")
CC = os.path.join(ROOT, "AT-V2.exe")
OBJ = os.path.join(ROOT, "atl_aui3.obj")

SOURCE = r'''引用.文件("../../标准库/AUI3/入口.at");
外部("atl_a3_sleep") 声明 睡眠(毫秒: i64) -> i64;
外部("atl_a3_present_pixel") 声明 读呈现(win:i64,x:i64,y:i64) -> i64;
图形.无头(假);
图形.层(1);
图形.后端(图形.GL());
设 窗口 = 0;
图形.创建(64x48){
    窗口 = 获取.ID();
    窗.填充(蓝, 100);
};
窗.激活(窗口);
窗.运行(1);
睡眠(200);
打印(图形.窗口信息());
// 标题栏可能把客户区撑宽，使用物理中心，不读取适应模式的留白。
设 物理 = __a3_physical(窗口);
打印("回退蓝=" + ((读呈现(窗口,(物理 >> 32)/2,(物理 & 0xFFFFFFFF)/2) & 0xFFFFFF) == 蓝));
窗.闭(窗口);
'''


def main() -> int:
    os.makedirs(TMP, exist_ok=True)
    src = os.path.join(TMP, "app.at")
    exe = os.path.join(TMP, "app.exe")
    with open(src, "w", encoding="utf-8", newline="\n") as f:
        f.write(SOURCE)
    if os.path.exists(exe):
        os.remove(exe)
    cp = subprocess.run(
        [CC, "-exe", os.path.relpath(src, ROOT), os.path.relpath(OBJ, ROOT)],
        cwd=ROOT, capture_output=True, text=True, encoding="utf-8",
        errors="replace", timeout=180,
    )
    if cp.returncode != 0 or not os.path.exists(exe):
        print("编译失败")
        print((cp.stdout or "")[-1200:])
        print((cp.stderr or "")[-1200:])
        return 1
    env = dict(os.environ)
    env["AUI3_FORCE_GL_FAIL"] = "1"
    rp = subprocess.run([exe], cwd=ROOT, env=env, capture_output=True, text=True,
                        encoding="utf-8", errors="replace", timeout=60)
    text = (rp.stdout or "") + "\n" + (rp.stderr or "")
    print(text.strip())
    ok = (rp.returncode == 0 and "backend=3" in text and "fallback=1" in text
          and "composition=1" in text and "回退蓝=true" in text)
    print("AUI3_GL_FALLBACK", "OK" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
