"""对比同一场景在不同图形后端生成的像素。"""
from __future__ import annotations

import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.abspath(__file__))
TMP = os.path.join(ROOT, "_T2")
CC = os.path.join(ROOT, "AT-V2.exe")
OBJ = os.path.join(ROOT, "atl_aui3.obj")
SRC = os.path.join(TMP, "golden_aui3.at")


def main() -> int:
    try:
        from PIL import Image, ImageChops
    except Exception:
        print("Pillow 不可用，跳过 golden")
        return 2
    os.makedirs(TMP, exist_ok=True)
    source = '''引用.文件("../标准库/AUI3/入口.at");
图形.层(1);
设 窗口 = 0;
图形.创建(96x64){
    窗口 = 获取.ID();
    窗.填充(0x102030, 100);
    按钮(红, 100, 30x16, 10, 10, "A"){};
    窗.运行(1);
    图形.截图("_T2/golden_{bmp}.bmp");
    窗.闭(窗口);
};
'''
    imgs = {}
    for backend in ("CPU", "GDI", "GL", "D3D", "D2D", "VK"):
        text = source.replace("{bmp}", backend)
        with open(SRC, "w", encoding="utf-8", newline="\n") as f:
            f.write(text)
        exe = os.path.splitext(SRC)[0] + ".exe"
        cp = subprocess.run([CC, "--headless", "--backend=" + backend, "-exe",
                             os.path.relpath(SRC, ROOT), os.path.relpath(OBJ, ROOT)],
                            cwd=ROOT, capture_output=True, text=True, encoding="utf-8",
                            errors="replace", timeout=180)
        if cp.returncode != 0 or not os.path.exists(exe):
            print(backend, "编译失败", (cp.stdout or "")[-1000:], (cp.stderr or "")[-1000:])
            return 1
        rp = subprocess.run([exe], cwd=ROOT, capture_output=True, text=True,
                            encoding="utf-8", errors="replace", timeout=60)
        bmp = os.path.join(TMP, f"golden_{backend}.bmp")
        if rp.returncode != 0 or not os.path.exists(bmp):
            print(backend, "运行/截图失败", (rp.stdout or ""), (rp.stderr or "")[-1000:])
            return 1
        imgs[backend] = Image.open(bmp).convert("RGBA")
    base = imgs["CPU"]
    ok = True
    for backend, im in imgs.items():
        diff = ImageChops.difference(base, im)
        bbox = diff.getbbox()
        print(f"CPU vs {backend}: {'IDENTICAL' if bbox is None else 'DIFF ' + str(bbox)}")
        ok = ok and bbox is None
    print("AUI3_GOLDEN", "OK" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
