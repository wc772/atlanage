"""AUI3 包含文件错误定位：被包含文件里的语法错误必须报该文件，而不是只报主文件。"""
from __future__ import annotations

import os
import subprocess
import sys

ROOT = os.path.dirname(os.path.abspath(__file__))
TMP = os.path.join(ROOT, "_T2", "include_diag")
CC = os.environ.get("AT_CC") or os.path.join(ROOT, "AT-V2.exe")
OBJ = os.environ.get("AT_OBJ") or os.path.join(ROOT, "atl_aui3.obj")


def main() -> int:
    os.makedirs(TMP, exist_ok=True)
    module = os.path.join(TMP, "bad_module.at")
    mainf = os.path.join(TMP, "main.at")
    with open(module, "w", encoding="utf-8", newline="\n") as f:
        f.write("设 坏模块 = ;\n")   # 语法错误
    with open(mainf, "w", encoding="utf-8", newline="\n") as f:
        f.write('引用.文件("../../标准库/AUI3/入口.at");\n')
        f.write('引用.文件("bad_module.at");\n')
        f.write('打印("不应通过");\n')
    cp = subprocess.run([CC, "-exe", os.path.relpath(mainf, ROOT), os.path.relpath(OBJ, ROOT)],
                        cwd=ROOT, capture_output=True, text=True, encoding="utf-8",
                        errors="replace", timeout=180)
    text = (cp.stdout or "") + (cp.stderr or "")
    print(text.strip()[-1500:])
    ok = cp.returncode != 0 and "bad_module.at" in text and "第1行" in text and "第4列" in text

    # 语义错误也必须落回被包含文件。
    sem = os.path.join(TMP, "bad_semantic.at")
    main2 = os.path.join(TMP, "main_semantic.at")
    with open(sem, "w", encoding="utf-8", newline="\n") as f:
        f.write("声明 语义坏函数(){\n")
        f.write("    设 x = 未定义的名字;\n")
        f.write("};\n")
    with open(main2, "w", encoding="utf-8", newline="\n") as f:
        f.write('引用.文件("../../标准库/AUI3/入口.at");\n')
        f.write('引用.文件("bad_semantic.at");\n')
    cp2 = subprocess.run([CC, "-exe", os.path.relpath(main2, ROOT), os.path.relpath(OBJ, ROOT)],
                         cwd=ROOT, capture_output=True, text=True, encoding="utf-8",
                         errors="replace", timeout=180)
    text2 = (cp2.stdout or "") + (cp2.stderr or "")
    print(text2.strip()[-1500:])
    ok2 = cp2.returncode != 0 and "bad_semantic.at" in text2 and "第2行" in text2
    ok = ok and ok2
    print("INCLUDE_DIAG", "OK" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    raise SystemExit(main())
