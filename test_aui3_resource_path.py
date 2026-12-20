#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""验证图形资源可从可执行文件所在目录加载。"""
from __future__ import annotations

import os
import shutil
import subprocess
import sys

ROOT = os.path.dirname(os.path.abspath(__file__))
TMP = os.path.join(ROOT, "_T2", "res_path")
CC = os.path.join(ROOT, "AT-V2.exe")
OBJ = os.path.join(ROOT, "atl_aui3.obj")
RES_SRC = os.path.join(ROOT, "测试", "资源", "AUI3", "px.png")

SOURCE = r'''引用.文件("../../标准库/AUI3/入口.at");
图形.无头(真);
图形.层(1);
设 窗口 = 0;
设 好 = 0;
图形.创建(64x48){
    窗口 = 获取.ID();
    设 p = 图片("px.png", [16, 16], 0, 0){};
    如果(p.图片句柄 > 0){ 好 = 1; };
};
打印("资源路径=" + 好);
打印("PASS RES");
'''


def main() -> int:
    os.makedirs(TMP, exist_ok=True)
    src = os.path.join(TMP, "app.at")
    with open(src, "w", encoding="utf-8", newline="\n") as f:
        f.write(SOURCE)
    exe = os.path.join(TMP, "app.exe")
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
    shutil.copy2(RES_SRC, os.path.join(TMP, "px.png"))
    # 保证 cwd（仓库根）没有 px.png，逼出 exe 目录回退。
    assert not os.path.exists(os.path.join(ROOT, "px.png"))
    rp = subprocess.run([exe], cwd=ROOT, capture_output=True, text=True,
                        encoding="utf-8", errors="replace", timeout=60)
    text = (rp.stdout or "") + "\n" + (rp.stderr or "")
    ok = rp.returncode == 0 and "资源路径=1" in text and "PASS RES" in text
    print(text.strip())
    print("AUI3_RESOURCE_PATH", "OK" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
