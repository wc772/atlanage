#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""测试 AUI3 图片缓存的 64 MiB LRU 淘汰规则。"""
from __future__ import annotations

import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.abspath(__file__))
TMP = os.path.join(ROOT, "_T2", "lru")
CC = os.path.join(ROOT, "AT-V2.exe")
OBJ = os.path.join(ROOT, "atl_aui3.obj")
COUNT = 5
SIZE = 2048

SOURCE = r'''引用.文件("../../标准库/AUI3/入口.at");
外部("atl_a3_image_load") 声明 载入(路径: s) -> i64;
外部("atl_a3_image_cache_bytes") 声明 缓存字节() -> i64;
外部("atl_a3_image_cache_evictions") 声明 淘汰数() -> i64;

图形.无头(真);
图形.层(1);
图形.创建(8x8){};
设 i = 0;
循环(i < 5){
    设 p = "_T2/lru/l" + i + ".png";
    载入(p);
    i = i + 1;
};
打印("缓存MB=" + (缓存字节() / 1048576));
打印("淘汰=" + 淘汰数());
打印("PASS LRU");
'''


def main() -> int:
    try:
        from PIL import Image
    except Exception:
        print("Pillow 不可用，跳过 LRU")
        return 2
    os.makedirs(TMP, exist_ok=True)
    for i in range(COUNT):
        path = os.path.join(TMP, f"l{i}.png")
        if not os.path.exists(path):
            Image.new("RGBA", (SIZE, SIZE), (i * 30, 40, 50, 255)).save(path)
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
    rp = subprocess.run([exe], cwd=ROOT, capture_output=True, text=True,
                        encoding="utf-8", errors="replace", timeout=120)
    text = (rp.stdout or "") + "\n" + (rp.stderr or "")
    print(text.strip())
    ok = (rp.returncode == 0 and "缓存MB=64" in text and "PASS LRU" in text
          and "淘汰=" in text and "淘汰=0" not in text)
    print("AUI3_LRU", "OK" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
