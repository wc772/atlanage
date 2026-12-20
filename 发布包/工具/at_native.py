"""Atlanage x64 freestanding target driver, invoked by AT-V2.exe."""
import argparse
from dataclasses import asdict
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys
import tempfile

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from at_native_frontend import CC_ATTR, TYPES, CompileError, Parser, Signature, Token, symbol, tokens


def arguments(args):
    parser = argparse.ArgumentParser(prog="AT-V2.exe -freestanding", allow_abbrev=False)
    parser.add_argument("-freestanding", "--freestanding", action="store_true")
    parser.add_argument("-target", "--target", choices=["x86_64-none", "x86_64-uefi"], action="append")
    modes = parser.add_mutually_exclusive_group()
    for flag in ("c", "S", "link", "check", "exe"):
        modes.add_argument("-" + flag, action="store_true")
    regs = parser.add_mutually_exclusive_group()
    regs.add_argument("-simd", action="store_true")
    regs.add_argument("-no-simd", "-no-fp", action="store_false", dest="simd")
    parser.set_defaults(simd=False)
    parser.add_argument("-out", "-o", type=Path)
    parser.add_argument("-entry")
    parser.add_argument("-base", type=lambda s: int(s, 0))
    parser.add_argument("-O", choices=("0", "1", "2", "3", "s"), default="2")
    parser.add_argument("-g", "-debug", action="store_true")
    parser.add_argument("-A", action="store_true")
    parser.add_argument("inputs", nargs="+")
    options = parser.parse_intermixed_args(args)
    if options.target and len(options.target) != 1:
        parser.error("只能指定一个构建目标")
    options.target = options.target[0] if options.target else "x86_64-none"
    if options.base is not None and not (0 <= options.base <= 0xffffffffffff0000
                                         and options.base % 65536 == 0):
        parser.error("-base 必须是 64 KiB 对齐的地址")
    if (options.c or options.S or options.check) and options.base is not None:
        parser.error("-base 仅用于镜像链接")
    return options


def run(tool, *args):
    path = shutil.which(tool)
    if not path:
        raise CompileError(f"找不到 {tool}，请检查 LLVM 的 bin 目录是否在 PATH 中")
    env = os.environ.copy()
    for key in ("CL", "_CL_", "LINK", "_LINK_"):
        env.pop(key, None)
    proc = subprocess.run([path, *args], capture_output=True, timeout=180, env=env)
    output = (proc.stdout + proc.stderr).decode("utf-8", "replace")
    if proc.returncode:
        raise CompileError(output.strip() or f"{tool} 退出码 {proc.returncode}")
    return output


def compile_unit(opts, source, obj, *, runtime=False):
    args = ["--target=x86_64-pc-windows-msvc", "-std=c11", "-ffreestanding", "-nostdinc",
            "-fno-stack-protector", "-mno-stack-arg-probe", "-mno-red-zone", "-fno-builtin",
            "-fno-omit-frame-pointer", "-fno-optimize-sibling-calls", "-funwind-tables",
            "-fno-strict-aliasing", "-masm=intel", "-Werror", "-Wuninitialized",
            "-Wimplicit-int-conversion", "-Wint-conversion", "-Wreturn-type",
            "-Wshift-count-negative", "-Wshift-count-overflow", "-Wno-parentheses-equality",
            "-Wconstant-conversion", "-Wfloat-conversion", "-Werror=return-stack-address",
            "-Werror=integer-overflow", "-Werror=array-bounds",
            "-include", HERE / "at_native.h", "-O" + opts.O]
    if not opts.simd or runtime:
        args.append("-mgeneral-regs-only")
    if opts.g:
        args += ["-g", "-gcodeview"]
    if not runtime:
        args += ["-fsanitize=signed-integer-overflow,integer-divide-by-zero,shift,implicit-integer-truncation",
                 "-fsanitize-trap=all"]
    run("clang", *args, "-S" if opts.S else "-c", source, "-o", obj)


def check_registers(path):
    # -mgeneral-regs-only cannot constrain hand-written assembly or foreign COFF.
    listing = run("llvm-objdump", "-d", "--no-show-raw-insn", path)
    for line in listing.splitlines():
        match = re.match(r"^\s*[0-9a-f]+:\s+([a-z0-9]+)\s*(.*)$", line)
        if not match:
            continue
        op, operands = match.groups()
        if (re.search(r"%(?:[xyz]?mm\d+|st\b|k\d+)", operands) or
                op.startswith(("fld", "fst", "fadd", "fsub", "fmul", "fdiv", "fx", "xsave", "xrstor")) or
                op in {"emms", "vzeroupper", "vzeroall", "ldmxcsr", "stmxcsr", "fninit", "finit"}):
            raise CompileError(f"通用寄存器目标中出现浮点或向量指令: {line.strip()}")


def object_info(path):
    """Read standard AMD64 COFF symbols, excluding auxiliary records."""
    data = path.read_bytes()
    machine, count, _, pos, size, optional, _ = struct.unpack_from("<HHIIIHH", data)
    strings = pos + size * 18
    if machine != 0x8664 or not count or optional or pos < 20 + count * 40 or strings + 4 > len(data):
        raise CompileError(f"需要带符号表的 AMD64 COFF 目标文件: {path}")
    table_size, = struct.unpack_from("<I", data, strings)
    if table_size < 4 or strings + table_size > len(data):
        raise CompileError(f"无效的 COFF 字符串表: {path}")
    for index in range(count):
        header = 20 + index * 40
        section = struct.unpack_from("<8s", data, header)[0].rstrip(b"\0")
        if section == b".drectve":
            length, offset = struct.unpack_from("<II", data, header + 16)
            directives = data[offset:offset+length]
            # Clang retains interrupt handlers and explicit sections via /INCLUDE.
            if len(directives) != length or not all(
                    re.fullmatch(rb"/INCLUDE:[A-Za-z_][A-Za-z_0-9]*", part)
                    for part in directives.split()):
                raise CompileError(f"裸机目标不接受隐式库或链接选项: {path}")
    defined, missing, functions = set(), set(), set()
    while pos < strings:
        raw, _, section, kind, storage, aux = struct.unpack_from("<8sIhHBB", data, pos)
        pos += 18 * (1 + aux)
        if pos > strings or section > count:
            raise CompileError(f"无效的 COFF 符号表: {path}")
        if storage != 2:
            continue
        if raw[:4] == b"\0" * 4:
            off = strings + int.from_bytes(raw[4:], "little")
            end = data.find(b"\0", off, strings + table_size)
            if off < strings + 4 or end <= off:
                raise CompileError(f"无效的 COFF 符号名称: {path}")
            raw = data[off:end]
        name = raw.rstrip(b"\0").decode("utf-8")
        if name.startswith(("__imp_", "atl_", "__atl_", "rt_gc_", "rt_mm_")):
            raise CompileError(f"禁止宿主符号 {name}: {path}")
        (missing if section == 0 else defined).add(name)
        if section > 0 and kind & 0x30 == 0x20:
            functions.add(name)
    return defined, missing, functions


def check_image(path, efi, base):
    image = path.read_bytes()
    pe = struct.unpack_from("<I", image, 60)[0]
    signature, machine, sections = struct.unpack_from("<4sHH", image, pe)
    header = pe + 24
    magic = struct.unpack_from("<H", image, header)[0]
    entry = struct.unpack_from("<I", image, header + 16)[0]
    address = struct.unpack_from("<Q", image, header + 24)[0]
    subsystem = struct.unpack_from("<H", image, header + 68)[0]
    if (signature != b"PE\0\0" or machine != 0x8664 or magic != 0x20b or
            subsystem != (10 if efi else 1) or not entry or address != base):
        raise CompileError("PE32+ 入口、架构、子系统或链接地址错误")
    for index in (1, 12, 13):
        if any(struct.unpack_from("<II", image, header + 112 + 8 * index)):
            raise CompileError("裸机镜像包含 DLL 导入")
    rva, length = struct.unpack_from("<II", image, header + 112 + 8 * 5)
    if not rva or length < 10:
        raise CompileError("缺少基址重定位")
    table = header + struct.unpack_from("<H", image, pe + 20)[0]
    for i in range(sections):
        off = table + 40 * i
        size, addr = struct.unpack_from("<II", image, off + 8)
        flags = struct.unpack_from("<I", image, off + 36)[0]
        if addr <= entry < addr + size and flags & 0x20000000:
            return
    raise CompileError("入口不在可执行段")


def choose_entry(signatures, name, efi):
    if not name:
        candidates = ("efi_main", "EfiMain", "开始") if efi else ("kernel_main", "_start", "开始")
        name = next((n for n in candidates if any(n in (s.name, s.export)
                     for s in signatures.values())), candidates[0])
    fn = signatures.get(name) or next((s for s in signatures.values() if s.name == name), None)
    if not fn:
        return symbol(name)
    if fn.interrupt or fn.abi == "sysv":
        raise CompileError("镜像入口需要 x64 Microsoft 调用约定")
    if efi:
        if (fn.result not in ("u64", "usize", "i64") or len(fn.args) != 2 or
                not all(t in ("p", "usize", "u64") or t.endswith("*") for t in fn.args)):
            raise CompileError("EFI 入口需要两个指针宽度参数并返回 64 位状态")
    return fn.export


def native_meta(path, parsed, opts):
    if parsed.entry and opts.entry and parsed.entry != opts.entry:
        raise CompileError("命令行入口和源码入口冲突")
    return dict(format="AOS-COFF-1", sha256=hashlib.sha256(path.read_bytes()).hexdigest(),
                simd=opts.simd, entry=opts.entry or parsed.entry,
                layouts=parsed.layouts, functions=[asdict(fn) for fn in parsed.functions.values()
                                                   if fn.name not in parsed.local_functions])


def valid_meta(info):
    def ident(name):
        return isinstance(name, str) and name.isidentifier()

    def scalar(value):
        if not isinstance(value, str):
            return False
        base = value.removeprefix("volatile ").rstrip("*")
        return base in TYPES.values() or base in layouts

    def types(args):
        return isinstance(args, list) and all(map(scalar, args))

    layouts = info.get("layouts")
    if (not isinstance(layouts, dict) or type(info.get("simd")) is not bool or
            "entry" not in info or info["entry"] is not None and not ident(info["entry"]) or
            not isinstance(info.get("functions"), list)):
        return False
    for name, layout in layouts.items():
        if not ident(name) or not isinstance(layout, list) or not layout:
            return False
        if layout[0] == "fn":
            if (not name.startswith("fn_") or len(layout) != 4 or layout[1] not in CC_ATTR.values()
                    or not scalar(layout[2]) or not types(layout[3])):
                return False
        elif layout[0] == "struct":
            if (not name.startswith("s_") or len(layout) != 3 or not isinstance(layout[2], list)
                    or layout[1] is not None and (type(layout[1]) is not int or layout[1] not in (1, 2, 4, 8, 16))):
                return False
            for field in layout[2]:
                if (not isinstance(field, list) or len(field) != 3 or not ident(field[0]) or not scalar(field[1])
                        or not isinstance(field[2], str) or not re.fullmatch(r"(?:\[[1-9]\d*\])*", field[2])):
                    return False
        else:
            return False
    exports = set()
    for item in info["functions"]:
        if (not isinstance(item, dict) or item.keys() != Signature.__annotations__.keys()
                or not ident(item["name"]) or not ident(item["export"]) or not item["export"].isascii()
                or item["export"] in exports or not scalar(item["result"]) or not types(item["args"])
                or not isinstance(item["abi"], str) or item["abi"] not in CC_ATTR
                or type(item["external"]) is not bool or type(item["interrupt"]) is not bool):
            return False
        exports.add(item["export"])
    return True


def read_meta(path, functions):
    meta = Path(str(path) + ".atmeta")
    if not meta.exists():
        return None  # A plain COFF input from another compiler has no Atlanage ABI manifest.
    try:
        info = json.loads(meta.read_text(encoding="utf-8"))
    except (ValueError, RecursionError) as exc:
        raise CompileError(f"无法解析裸机元数据: {meta}") from exc
    if (not isinstance(info, dict) or info.get("format") != "AOS-COFF-1" or
            info.get("sha256") != hashlib.sha256(path.read_bytes()).hexdigest()):
        raise CompileError(f"目标文件与裸机元数据不匹配: {path}")
    if not valid_meta(info) or functions != {f["export"] for f in info["functions"] if not f["external"]}:
        raise CompileError(f"裸机元数据结构或公开函数表无效: {meta}")
    return info


def merge_abi(metadata, opts):
    entry = opts.entry
    signatures = {}
    layouts = {}
    for info in metadata:
        if info is None:
            continue
        if info["simd"] and not opts.simd:
            raise CompileError("不可将 -simd 对象链接到通用寄存器镜像")
        for key, layout in info["layouts"].items():
            if key in layouts and layouts[key] != layout:
                raise CompileError(f"同名结构或函数指针布局不一致: {key}")
            layouts[key] = layout
        if info["entry"]:
            if entry and entry != info["entry"]:
                raise CompileError("多个对象或命令行指定了不同入口")
            entry = info["entry"]
        for item in info["functions"]:
            fn = Signature(**{**item, "args": tuple(item["args"])})
            prev = signatures.get(fn.export)
            if prev:
                if (prev.args, prev.result, CC_ATTR[prev.abi], prev.interrupt) != (
                        fn.args, fn.result, CC_ATTR[fn.abi], fn.interrupt):
                    raise CompileError(f"原生函数签名或调用约定不匹配: {fn.export}")
                if fn.external:
                    continue
            signatures[fn.export] = fn
    return choose_entry(signatures, entry, opts.target.endswith("uefi"))


def link(opts, work, objects, dest, entry, missing):
    efi = opts.target == "x86_64-uefi"
    base = opts.base if opts.base is not None else (0 if efi else 0x200000)
    # Keep a relocated pointer to the actual entry even for fully PC-relative code.
    address = work / "image_entry.c"
    address.write_text(f'extern void start(void) __asm__("{entry}");\n'
                       'void (*const aos_image_entry)(void) = start;\n', encoding="ascii")
    compile_unit(opts, address, work / "image_entry.obj", runtime=True)
    files = [*objects, work / "image_entry.obj"]
    if missing & MEMORY:
        compile_unit(opts, HERE / "at_native_memory.c", work / "memory.obj", runtime=True)
        files.append(work / "memory.obj")
    args = ["/machine:x64", "/nodefaultlib", "/fixed:no", "/dynamicbase", "/incremental:no",
            "/timestamp:0", "/opt:ref,noicf", "/include:aos_image_entry", "/entry:" + entry,
            "/subsystem:" + ("efi_application" if efi else "native"),
            f"/base:{base:#x}", f"/map:{dest}.map", f"/out:{dest}"]
    if opts.g:
        args += ["/debug:full", f"/pdb:{dest}.pdb", f"/pdbaltpath:{dest.name}.pdb"]
    run("lld-link", *args, *files)
    check_image(dest, efi, base)


MEMORY = {"memcpy", "memmove", "memset", "memcmp"}


def publish(dest, out, extensions):
    # Publish the main file last. Keep prior sidecars until the whole group is in place.
    changes = []
    for ext in (*extensions, ""):
        source, target = Path(str(dest) + ext), Path(str(out) + ext)
        if not source.is_file() or target.is_symlink() or target.exists() and not target.is_file():
            raise CompileError(f"无法发布输出文件: {target}")
        backup = None
        if ext and target.exists():
            backup = dest.parent.parent / ("previous" + ext)
            shutil.copy2(target, backup)
        changes.append((source, target, backup))
    installed = []
    try:
        for source, target, backup in changes:
            os.replace(source, target)
            installed.append((target, backup))
    except OSError:
        for target, backup in reversed(installed):
            if backup is None:
                target.unlink(missing_ok=True)
            else:
                os.replace(backup, target)
        raise


def main(cc, opts):
    paths = [Path(item).resolve() for spec in opts.inputs for item in spec.split(",")]
    sources = [path for path in paths if path.suffix.lower() == ".at"]
    inputs = [path for path in paths if path.suffix.lower() in (".o", ".obj")]
    if len(paths) != len(inputs) + len(sources) or not all(path.is_file() for path in paths):
        raise CompileError("输入必须是存在的 .at 源码或 .obj/.o 目标文件")
    if opts.link and sources or not opts.link and not sources:
        raise CompileError("-link 仅接受目标文件，源码请直接编译")
    if inputs and (opts.S or opts.c or opts.check):
        raise CompileError("此编译模式不接受附加对象")
    suffix = ".s" if opts.S else ".obj" if opts.c else ".efi" if opts.target.endswith("uefi") else ".sys"
    out = (opts.out or paths[0].with_suffix(suffix)).resolve()
    if not opts.check and (out in paths or out == cc or out in (cc.parent / "atl_rt.obj",
                           cc.parent / "atl_rt_boot.obj") or out.suffix.lower() in (".at", ".py", ".h", ".c", ".atmeta")):
        raise CompileError("禁止覆盖输入文件或工具链")
    if not opts.check and not out.parent.is_dir():
        raise CompileError(f"输出目录不存在: {out.parent}")
    rows = [item for path in sources for item in tokens(cc, path)]
    rows.append(Token(0, "", paths[0], rows[-1].line if rows else 1))
    parsed = Parser(rows, not opts.simd)
    code = parsed.parse()
    if sources and not parsed.functions and not parsed.declarations:
        raise CompileError("未发现原生声明")
    with tempfile.TemporaryDirectory(prefix="aos-", dir=None if opts.check else out.parent) as folder:
        work = Path(folder)
        (work / "output").mkdir()
        dest = work / "output" / out.name
        definitions, missing = set(), set()
        metadata = []
        extensions = ()
        for path in inputs:
            defined, required, functions = object_info(path)
            definitions.update(defined)
            missing.update(required)
            metadata.append(read_meta(path, functions))
            if not opts.simd:
                check_registers(path)
        if sources:
            source = work / "unit.c"
            source.write_text(code, encoding="utf-8")
            obj = dest if opts.c or opts.S else work / "unit.obj"
            compile_unit(opts, source, obj)
            if opts.S:
                obj = work / "check.obj"
                run("clang", "--target=x86_64-pc-windows-msvc", "-x", "assembler", "-c",
                    dest, "-o", obj)
            if parsed.has_asm and not opts.simd:
                check_registers(obj)
            defined, required, _ = object_info(obj)
            implicit = required - parsed.externals - MEMORY
            if implicit:
                raise CompileError(f"未声明的外部依赖: {sorted(implicit)}")
            definitions.update(defined)
            missing.update(required)
            inputs.insert(0, obj)
            metadata.insert(0, native_meta(obj, parsed, opts))
        if opts.check or opts.c or opts.S:
            if opts.entry or parsed.entry:
                name = merge_abi(metadata, opts)
                if name not in definitions:
                    raise CompileError(f"入口不存在或未公开: {name}")
            if opts.check:
                return
            if opts.c:
                sidecar = Path(str(dest) + ".atmeta")
                sidecar.write_text(json.dumps(metadata[0], ensure_ascii=False, indent=2), encoding="utf-8")
                extensions = (".atmeta",)
        else:
            missing -= definitions
            if missing - MEMORY:
                raise CompileError(f"存在未解析的外部依赖: {sorted(missing - MEMORY)}")
            entry = merge_abi(metadata, opts)
            if entry not in definitions:
                raise CompileError(f"入口不存在或未公开: {entry}")
            link(opts, work, inputs, dest, entry, missing)
            extensions = (".map", ".pdb") if opts.g else (".map",)
        publish(dest, out, extensions)
        if opts.A:
            print(f"[AOS] {opts.target} {out} functions={len(parsed.functions)} simd={opts.simd}")


if __name__ == "__main__":
    try:
        main(Path(sys.argv[1]).resolve(strict=True), arguments(sys.argv[2:]))
    except (CompileError, OSError, ValueError, TypeError, KeyError, struct.error,
            subprocess.TimeoutExpired, RecursionError) as exc:
        sys.exit(f"[AOS] {exc}")
