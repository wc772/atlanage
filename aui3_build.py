#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""从 .at 入口或 JSON 清单构建 AUI3 应用，写入图标、版本和字体资源。"""
from __future__ import annotations

import argparse
import ctypes
import json
import os
import re
import shutil
import subprocess
import sys
from ctypes import wintypes

ROOT = os.path.dirname(os.path.abspath(__file__))
CC = os.path.join(ROOT, "AT-V2.exe")
OBJ = os.path.join(ROOT, "atl_aui3.obj")
RCEDIT = os.path.join(ROOT, "工具", "rcedit.exe")
RT_RCDATA = 10
RT_GROUP_ICON = 14
RT_VERSION = 16


def err(code: str, msg: str) -> int:
    print(f"[AUI3-{code}] {msg}", file=sys.stderr)
    return 1


def resolve(base: str, p: str) -> str:
    if not p:
        return ""
    return p if os.path.isabs(p) else os.path.normpath(os.path.join(base, p))


def load_manifest(path: str):
    if path.lower().endswith(".at"):
        # 无清单的普通窗口：同目录输出，并带上系统后端和内置通路的默认字体。
        return {
            "name": os.path.splitext(os.path.basename(path))[0],
            "version": "1.0.0.0",
            "entry": path,
            "fonts": [{"family": "Noto Sans SC", "file": os.path.join(
                ROOT, "third_party", "fonts", "NotoSansSC-Regular.otf")}],
        }
    try:
        with open(path, "r", encoding="utf-8-sig") as fh:
            man = json.load(fh)
    except FileNotFoundError:
        raise ValueError(("0901", f"清单不存在: {path}"))
    except json.JSONDecodeError as e:
        raise ValueError(("0901", f"清单 JSON 非法: {e}"))
    if not isinstance(man, dict):
        raise ValueError(("0901", "清单必须是 JSON 对象"))
    for k in ("name", "version", "entry"):
        if not man.get(k):
            raise ValueError(("0902", f"清单缺少 {k}"))
    if not re.fullmatch(r"\d+\.\d+\.\d+\.\d+", str(man["version"])):
        raise ValueError(("0902", f"version 必须是 a.b.c.d: {man['version']}"))
    if man.get("subsystem", "gui") not in ("gui", "cui"):
        raise ValueError(("0902", "subsystem 只能是 gui/cui"))
    return man


def update_resources(exe: str, fonts, dry: bool) -> int:
    """fonts: [(path, family), ...]；写 AUI3FONT<n> 与 AUI3FONTNAMES。"""
    if not fonts:
        return 0
    if dry:
        print(f"[dry-run] UpdateResource {len(fonts)} font(s) -> {exe}")
        return 0
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.BeginUpdateResourceW.argtypes = [wintypes.LPCWSTR, wintypes.BOOL]
    k32.BeginUpdateResourceW.restype = wintypes.HANDLE
    k32.UpdateResourceW.argtypes = [wintypes.HANDLE, wintypes.LPVOID, wintypes.LPCWSTR,
                                    wintypes.WORD, wintypes.LPVOID, wintypes.DWORD]
    k32.UpdateResourceW.restype = wintypes.BOOL
    k32.EndUpdateResourceW.argtypes = [wintypes.HANDLE, wintypes.BOOL]
    k32.EndUpdateResourceW.restype = wintypes.BOOL
    h = k32.BeginUpdateResourceW(exe, False)
    if not h:
        raise OSError(ctypes.get_last_error(), "BeginUpdateResource 失败")
    meta = []
    try:
        for i, (fp, family) in enumerate(fonts):
            with open(fp, "rb") as fh:
                data = fh.read()
            name = f"AUI3FONT{i}"
            buf = ctypes.create_string_buffer(data, len(data))
            if not k32.UpdateResourceW(h, ctypes.c_void_p(RT_RCDATA), name, 0,
                                       ctypes.cast(buf, wintypes.LPVOID), len(data)):
                raise OSError(ctypes.get_last_error(), f"UpdateResource {name} 失败")
            meta.append(f"{i}\t{family}")
        if meta:
            text = ("\n".join(meta) + "\n").encode("utf-8")
            buf = ctypes.create_string_buffer(text, len(text))
            if not k32.UpdateResourceW(h, ctypes.c_void_p(RT_RCDATA), "AUI3FONTNAMES", 0,
                                       ctypes.cast(buf, wintypes.LPVOID), len(text)):
                raise OSError(ctypes.get_last_error(), "UpdateResource AUI3FONTNAMES 失败")
        if not k32.EndUpdateResourceW(h, False):
            raise OSError(ctypes.get_last_error(), "EndUpdateResource 失败")
    except Exception:
        k32.EndUpdateResourceW(h, True)
        raise
    return 0


def main(argv) -> int:
    ap = argparse.ArgumentParser()
    ap.add_argument("manifest", metavar="入口.at或工程.json")
    ap.add_argument("--dry-run", action="store_true")
    args = ap.parse_args(argv)
    mpath = os.path.abspath(args.manifest)
    base = os.path.dirname(mpath)
    try:
        man = load_manifest(mpath)
    except ValueError as e:
        code, msg = e.args[0]
        return err(code, msg)

    entry = resolve(base, man["entry"])
    output = resolve(base, man.get("output") or (os.path.splitext(os.path.basename(entry))[0] + ".exe"))
    icon = resolve(base, man.get("icon") or "")
    resources = [resolve(base, p) for p in man.get("resources") or []]
    fonts = []
    for item in man.get("fonts") or []:
        if isinstance(item, str):
            fp = resolve(base, item)
            family = os.path.splitext(os.path.basename(fp))[0]
        elif isinstance(item, dict):
            fp = resolve(base, item.get("file", ""))
            family = item.get("family", "")
        else:
            return err("0902", "fonts 项必须是字符串或 {file,family}")
        if not fp or not os.path.isfile(fp):
            return err("0902", f"字体不存在: {fp}")
        if not family:
            return err("0902", f"字体 family 为空: {fp}")
        fonts.append((fp, family))
    if not os.path.isfile(entry):
        return err("0902", f"入口不存在: {entry}")
    if icon and not os.path.isfile(icon):
        return err("0902", f"图标不存在: {icon}")
    for r in resources:
        if not os.path.isdir(r):
            return err("0902", f"资源目录不存在: {r}")

    print(f"[AUI3] 工程 {man['name']} -> {output}")
    if args.dry_run:
        print(f"[dry-run] compile {entry}")
        print(f"[dry-run] rcedit icon={icon or '-'} version={man['version']}")
        print(f"[dry-run] fonts={[f for _, f in fonts]} resources={resources}")
        return 0

    os.makedirs(os.path.dirname(output) or base, exist_ok=True)
    # 直接生成目标文件，避免在入口旁留下没有图标/字体或加载旧 DLL 的副本。
    cmd = [CC, "-exe", entry, OBJ, "-out=" + output]
    if man.get("subsystem", "gui") == "cui":
        cmd.append("-cui")
    cp = subprocess.run(cmd, cwd=ROOT, capture_output=True, text=True,
                        encoding="utf-8", errors="replace", timeout=300)
    if cp.returncode != 0 or not os.path.isfile(output):
        sys.stderr.write((cp.stdout or "")[-2000:] + (cp.stderr or "")[-2000:])
        return err("0902", "编译失败")

    if os.path.isfile(RCEDIT):
        rc = [RCEDIT, output]
        if icon:
            rc += ["--set-icon", icon]
        rc += ["--set-file-version", str(man["version"]),
               "--set-product-version", str(man["version"]),
               "--set-version-string", "ProductName", str(man["name"])]
        rp = subprocess.run(rc, capture_output=True, text=True,
                            encoding="utf-8", errors="replace", timeout=120)
        if rp.returncode != 0:
            return err("0902", f"rcedit 失败: {(rp.stdout or '') + (rp.stderr or '')}")
    elif icon:
        return err("0902", "缺少 rcedit，无法写图标")

    try:
        update_resources(output, fonts, False)
    except Exception as e:
        return err("0902", f"字体资源写入失败: {e}")

    outdir = os.path.dirname(output) or base
    for r in resources:
        dst = os.path.join(outdir, os.path.relpath(r, base))
        os.makedirs(dst, exist_ok=True)
        shutil.copytree(r, dst, dirs_exist_ok=True)
    backend_dll = os.path.join(ROOT, "atl_aui3_backends.dll")
    target_dll = os.path.join(outdir, "atl_aui3_backends.dll")
    if os.path.isfile(backend_dll) and os.path.realpath(backend_dll) != os.path.realpath(target_dll):
        shutil.copyfile(backend_dll, target_dll)
    print(f"[AUI3] OK {output} ({os.path.getsize(output)} B)")
    return 0


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
