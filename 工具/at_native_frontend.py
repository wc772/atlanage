"""Parse the freestanding subset of Atlanage from the self-hosted lexer's tokens."""
from dataclasses import dataclass
import json
from pathlib import Path
import re
import subprocess


class CompileError(Exception):
    pass


@dataclass(frozen=True)
class Token:
    kind: int
    text: str
    path: Path
    line: int

    def error(self, reason):
        raise CompileError(f"{self.path}:{self.line}: {reason}")

    def mark(self):
        return f'\n#line {self.line} "{self.path.as_posix()}"\n'


def tokens(cc, path, stack=()):
    path = path.resolve()
    if path in stack or len(stack) >= 64:
        raise CompileError(f"文件循环导入或嵌套过深: {path}")
    if not path.is_file() or path.suffix.lower() != ".at":
        raise CompileError(f"需要 .at 源文件: {path}")
    # Keep the same input bound when paired with older bootstrap lexers.
    if path.stat().st_size > 10_000_000 or "\0" in path.read_text(encoding="utf-8-sig"):
        raise CompileError(f"源码超过词法分析上限或含有空字符: {path}")
    p = subprocess.run([cc, "-native-tokens", path], capture_output=True, timeout=120)
    if p.returncode:
        raise CompileError(p.stderr.decode("utf-8", "replace").strip() or f"词法分析失败: {path}")
    rows = json.loads(p.stdout)
    if not rows or rows[-1][0] != 0:
        raise CompileError(f"词法分析输出不完整: {path}")
    punctuation = str.maketrans("：；【】（），＝＋－＊／｛｝", ":;[](),=+-*/{}")
    items = [Token(k, s if k == 3 else s.translate(punctuation), path, n) for k, s, n in rows]
    i = 0
    while i < len(items) - 1:
        t = items[i]
        if (t.kind != 3 and t.text in ("导入", "引用") and
                [a.text for a in items[i+1:i+4]] == [".", "文件", "("]):
            end = i + 4
            while end < len(items) - 1 and (items[end].kind == 3 or items[end].text != ")"):
                end += 1
            if end == len(items) - 1 or end == i + 4:
                t.error("文件导入缺少路径或右括号")
            name = "".join(a.text for a in items[i+4:end])
            yield from tokens(cc, path.parent / name, stack + (path,))
            i = end + 1
        else:
            yield t
            i += 1


TYPES = {name: name for name in (
    "i8", "u8", "i16", "u16", "i32", "u32", "i64", "u64", "isize", "usize",
    "f32", "f64", "void", "bool", "p",
)}
TYPES.update({"整数": "i32", "浮数": "f64", "浮点数": "f64", "布尔": "bool",
              "地址": "usize", "指针": "p", "无": "void"})
CC_ATTR = {"win64": "ms_abi", "efiapi": "ms_abi", "sysv": "sysv_abi"}
BINARY = {
    op: level for level, group in enumerate((
        "= += -= *= /= %= &= |= ^= <<= >>=", "||", "&&", "|", "^", "&", "== !=",
        "< > <= >=", "<< >>", "+ -", "* / %",
    ), 1) for op in group.split()
}
WORDS = {"且": "&&", "或": "||", "非": "!", "位与": "&", "位或": "|", "异或": "^",
         "左移": "<<", "右移": ">>", "取反": "~"}
INTRINSICS = {
    "内存.复制": "aos_copy", "内存.移动": "aos_move", "内存.清零": "aos_zero",
    "内存.填充": "aos_fill", "内存.屏障": "aos_fence", "内存.编译屏障": "aos_compiler_fence",
    "原子.比较交换": "aos_cas", "原子.读取": "aos_load", "原子.写入": "aos_store",
    "原子.加": "aos_add", "原子.交换": "aos_exchange",
    "硬件.停机": "aos_halt", "硬件.暂停": "aos_pause", "硬件.关中断": "aos_cli",
    "硬件.开中断": "aos_sti", "硬件.读取时钟": "aos_rdtsc", "硬件.刷新页": "aos_invlpg",
    "硬件.装载GDT": "aos_lgdt", "硬件.装载IDT": "aos_lidt", "硬件.断点": "aos_break",
    "硬件.读取标志": "aos_flags", "硬件.写入标志": "aos_set_flags",
    "硬件.读MSR": "aos_rdmsr", "硬件.写MSR": "aos_wrmsr", "硬件.CPUID": "aos_cpuid",
    "调试.故障": "aos_fault", "调试.帧指针": "aos_frame",
}
for bits in (8, 16, 32, 64):
    for verb, op in (("读", "read"), ("写", "write")):
        INTRINSICS[f"内存.{verb}{bits}"] = f"aos_{op}{bits}"
        INTRINSICS[f"内存.易失{verb}{bits}"] = f"aos_v{op}{bits}"
    if bits != 64:
        INTRINSICS[f"硬件.读端口{bits}"] = f"aos_in{bits}"
        INTRINSICS[f"硬件.写端口{bits}"] = f"aos_out{bits}"
for cr in (0, 2, 3, 4, 8):
    INTRINSICS[f"硬件.读CR{cr}"] = f"aos_get_cr{cr}"
    if cr != 2:
        INTRINSICS[f"硬件.写CR{cr}"] = f"aos_set_cr{cr}"


def symbol(name):
    if not name.isidentifier():
        raise CompileError(f"无效符号名: {name}")
    if name.isascii() and not name.startswith("at_utf8_"):
        return name
    return "at_utf8_" + name.encode().hex()


def quoted(value):
    return json.dumps(value, ensure_ascii=False)


@dataclass
class Signature:
    name: str
    export: str
    result: str
    args: tuple
    abi: str
    external: bool
    interrupt: bool


class Parser:
    def __init__(self, items, no_fp):
        self.items = items
        self.i = 0
        self.no_fp = no_fp
        self.types = TYPES.copy()
        self.structs = {}
        self.declarations = []
        self.prototypes = []
        self.bodies = []
        self.functions = {}
        self.entry = None
        self.unsafe = False
        self.naked = False
        self.uses_float = False
        self.externals = set()
        self.layouts = {}
        self.local_functions = set()
        self.constant_names = {}
        self.has_asm = False
        # Forward references to structures also work for self-referential pointers.
        for pos, item in enumerate(items[:-1]):
            if item.kind != 3 and item.text == "C结构":
                name = items[pos+1].text
                if name.isidentifier() and name not in TYPES:
                    self.types[name] = self.structs[name] = "s_" + name

    @property
    def here(self):
        return self.items[self.i]

    @property
    def word(self):
        t = self.here
        return WORDS.get(t.text, t.text) if t.kind != 3 else "<字符串>"

    def take(self):
        item = self.here
        if item.kind == 0:
            item.error("源码提前结束")
        self.i += 1
        return item

    def accept(self, word):
        if self.word == word:
            self.take()
            return True
        return False

    def require(self, word):
        if not self.accept(word):
            self.here.error(f"需要 {word}，实际为 {self.word!r}")

    def ident(self):
        item = self.take()
        if item.kind == 3 or not item.text.isidentifier():
            item.error(f"需要标识符，实际为 {item.text!r}")
        return item.text

    def string(self):
        item = self.take()
        if item.kind != 3 or "\0" in item.text:
            item.error("需要不含空字符的字符串常量")
        return item.text

    def number(self):
        item = self.take()
        if item.kind != 1 or item.text == "0x":
            item.error("需要整数字面量")
        return int(item.text, 16 if item.text.startswith("0x") else 10)

    def scalar_type(self):
        start = self.here
        volatile = self.accept("易失")
        name = self.ident()
        if name not in self.types:
            start.error(f"裸机目标不支持类型 {name}")
        value = self.types[name]
        if value in ("f32", "f64"):
            self.floating(start)
        while self.word in ("*", "**"):
            value += self.take().text
        if self.word in ("*=", "**="):
            t = self.here
            value += self.word[:-1]
            self.items[self.i] = Token(55, "=", t.path, t.line)
        return ("volatile " if volatile else "") + value

    def floating(self, token):
        if self.no_fp:
            token.error("当前目标禁止浮点和 SIMD，可显式指定 -simd")
        self.uses_float = True

    def array(self):
        result = ""
        while self.accept("["):
            count = self.number()
            if not 0 < count <= 0x7fffffff:
                self.here.error("定长数组长度越界")
            result += f"[{count}]"
            self.require("]")
        return result

    def begins_variable(self):
        if self.word in ("有", "易失", "设"):
            return True
        if self.word not in self.types:
            return False
        following = self.items[self.i+1].text
        return following.isidentifier() or following in ("*", "**")

    def arguments(self):
        self.require("(")
        args = []
        if not self.accept(")"):
            while True:
                args.append(self.expr())
                if self.accept(")"):
                    break
                self.require(",")
        return "(" + ", ".join(args) + ")"

    def builtin(self, prefix):
        self.require(".")
        method = self.ident()
        if prefix == "布局":
            self.require("(")
            kind = self.scalar_type()
            if method == "偏移":
                self.require(",")
                result = f"__builtin_offsetof({kind}, v_{self.ident()})"
            elif method in ("大小", "对齐"):
                op = "sizeof" if method == "大小" else "_Alignof"
                result = f"{op}({kind}{self.array()})"
            else:
                self.here.error("布局操作只支持大小、对齐和偏移")
            self.require(")")
            return result
        key = prefix + "." + method
        if key not in INTRINSICS:
            self.here.error(f"未知裸机内建 {key}")
        if prefix == "硬件" and not self.unsafe:
            self.here.error("硬件访问需要不安全块")
        return INTRINSICS[key] + self.arguments()

    def primary(self):
        t = self.here
        word = self.word
        if t.kind == 1:
            n = self.number()
            if n > 0xffffffffffffffff:
                t.error("整数常量超过 64 位")
            return str(n) + ("ULL" if n > 0x7fffffffffffffff else "")
        if t.kind == 2:
            self.floating(t)
            return self.take().text
        if t.kind == 3:
            return "((const u8*)" + quoted(self.string()) + ")"
        if self.accept("("):
            result = self.expr()
            self.require(")")
            return "(" + result + ")"
        if word in ("!", "~", "-", "+", "&", "*", "++", "--"):
            self.take()
            if word == "-" and self.here.kind == 1 and self.here.text.lstrip("0") == "9223372036854775808":
                # C parses the magnitude first. An unsigned literal would make comparisons unsigned.
                self.take()
                return "(-9223372036854775807LL - 1LL)"
            return f"({word} {self.expr(12)})"
        if self.accept("转换"):
            self.require("(")
            kind = self.scalar_type()
            self.require(",")
            value = self.expr()
            self.require(")")
            return f"(({kind})({value}))"
        if word in self.types and self.items[self.i+1].text == "(":
            kind = self.scalar_type()
            self.require("(")
            value = self.expr()
            self.require(")")
            return f"(({kind})({value}))"
        name = self.ident()
        if name in ("真", "True", "假", "False", "空"):
            return {"真": "1", "True": "1", "空": "((void*)0)"}.get(name, "0")
        if name in self.constant_names:
            return self.constant_names[name]
        if name in ("布局", "内存", "原子", "硬件", "调试") and self.word == ".":
            return self.builtin(name)
        if name in ("输出", "打印", "输入", "设", "创建", "异步", "等待", "尝试", "抛出",
                    "预处理", "线程", "系统", "编译", "接口", "分配", "释放", "结束", "固定"):
            t.error(f"裸机目标不支持 {name}")
        return "v_" + name

    def expr(self, minimum=1):
        result = self.primary()
        while True:
            word = self.word
            if word == "(":
                result += self.arguments()
            elif self.accept("["):
                result += "[" + self.expr() + "]"
                self.require("]")
            elif word in (".", "->"):
                self.take()
                result += word + "v_" + self.ident()
            elif word in ("++", "--"):
                result = f"({result}{self.take().text})"
            elif word in BINARY and BINARY[word] >= minimum:
                self.take()
                level = BINARY[word]
                rhs = self.expr(level if level == 1 else level + 1)
                result = f"({result} {word} {rhs})"
            else:
                return result

    def initializer(self):
        if self.word not in ("[", "{"):
            return self.expr()
        end = "]" if self.take().text == "[" else "}"
        values = []
        while not self.accept(end):
            values.append(self.initializer())
            if self.accept(end):
                break
            self.require(",")
        return "{" + (", ".join(values) if values else "0") + "}"

    def variable(self, global_scope=False, attr="", *, loop_init=False):
        constant = self.accept("有")
        typed_set = self.accept("设")
        if typed_set:
            name = self.ident()
            self.require(":")
            kind = self.scalar_type()
        else:
            kind = self.scalar_type() if self.word in self.types or self.word == "易失" else "i64"
            name = self.ident()
        names = []
        while True:
            suffix = self.array()
            if self.accept("="):
                value = self.initializer()
            elif constant or loop_init:
                self.here.error("循环变量必须初始化" if loop_init else "常量必须初始化")
            else:
                value = "{0}"
            names.append(f"v_{name}{suffix} = {value}")
            if typed_set or loop_init or not self.accept(","):
                break
            name = self.ident()
        # Repeat the pointer declarator for each name, unlike C's "T* a,b".
        if "*" in kind and len(names) > 1:
            stars = len(kind) - len(kind.rstrip("*"))
            kind = kind[:-stars]
            names = [("*" * stars) + ("const " if constant else "") + n for n in names]
            constant = False
        storage = "static " if global_scope else ""
        return storage + attr + kind + (" const " if constant else " ") + ", ".join(names)

    def block(self):
        self.require("{")
        parts = ["{"]
        while not self.accept("}"):
            parts.append(self.statement())
        return "".join(parts) + "}\n"

    def assertion(self):
        self.require("(")
        condition = self.expr()
        msg = self.string() if self.accept(",") else "Atlanage compile-time assertion"
        self.require(")")
        self.require(";")
        return f"_Static_assert({condition}, {quoted(msg)});"

    def statement(self):
        start = self.here
        return start.mark() + self.stmt()

    def stmt(self):
        word = self.word
        if self.accept(";"):
            return ";"
        if word == "{":
            return self.block()
        if self.accept("不安全"):
            old = self.unsafe
            self.unsafe = True
            result = self.block()
            self.unsafe = old
            return result
        if self.accept("编译期断言"):
            return self.assertion()
        if self.accept("汇编"):
            self.has_asm = True
            if not self.unsafe and not self.naked:
                self.here.error("内联汇编需要不安全块")
            self.require("(")
            asm = self.string()
            clobbers = []
            while self.accept(","):
                clobbers.append(quoted(self.string()))
            self.require(")")
            self.require(";")
            if self.naked:
                if clobbers:
                    self.here.error("裸函数使用基本汇编")
                return f"__asm__({quoted(asm)});"
            return f'__asm__ volatile({quoted(asm)} ::: "memory", "cc"' + "".join(
                ", " + reg for reg in clobbers) + ");"
        if self.naked:
            self.here.error("裸函数仅允许汇编")
        if word in ("如果", "假如", "判断"):
            self.take()
            self.require("(")
            condition = self.expr()
            self.require(")")
            if word == "判断":
                return f"switch ({condition})" + self.block()
            if self.word == ";":
                self.here.error("条件后需要语句或语句块")
            body = self.statement()
            if word == "假如":
                return f"while ({condition}) {{ {body} }}"
            result = f"if ({condition}) {{ {body} }}"
            while self.accept("又如果"):
                self.require("(")
                condition = self.expr()
                self.require(")")
                result += f" else if ({condition}) {{ {self.statement()} }}"
            if self.accept("否则"):
                result += f" else {{ {self.statement()} }}"
            return result
        if self.accept("是"):
            value = self.expr()
            self.require(":")
            return f"case {value}: ;"
        if self.accept("不是"):
            self.require(":")
            return "default: ;"
        if self.accept("若"):
            result = "do " + self.block()
            self.accept(";")
            self.require("假如")
            self.require("(")
            result += " while (" + self.expr() + ");"
            self.require(")")
            self.require(";")
            return result
        if self.accept("循环"):
            self.require("(")
            if self.begins_variable():
                init = self.variable(loop_init=True)
            else:
                lhs = self.expr(2)
                self.require("=")
                init = lhs + " = " + self.expr()
            if not self.accept(","):
                self.require(";")
            cond = self.expr()
            if not self.accept(","):
                self.require(";")
            step = "" if self.word == ")" else self.expr()
            self.require(")")
            return f"{init}; for (; {cond}; {step})" + self.block()
        if word in ("返回", "返回值"):
            self.take()
            result = "return" + ("" if self.word == ";" else " " + self.expr())
        elif word in ("跳出", "继续"):
            self.take()
            result = "break" if word == "跳出" else "continue"
        elif self.accept("来到"):
            result = "goto label_" + self.ident()
        elif self.here.kind != 0 and self.items[self.i+1].text == ":":
            result = "label_" + self.ident()
            self.require(":")
            return result + ": ;"
        elif self.begins_variable():
            result = self.variable()
        else:
            result = self.expr()
        self.require(";")
        return result + ";"

    def structure(self, pack):
        name = self.ident()
        if name not in self.structs:
            self.here.error(f"无效结构名称 {name}")
        self.require("{")
        fields = []
        shape = []
        while not self.accept("}"):
            field = self.ident()
            self.require(":")
            kind = self.scalar_type()
            array = self.array()
            shape.append([field, kind, array])
            fields.append(f"{kind} v_{field}{array};")
            self.require(";")
        self.layouts[self.structs[name]] = ["struct", pack, shape]
        result = f"struct s_{name} {{\n" + "\n".join(fields) + "\n};\n"
        if pack:
            result = f"#pragma pack(push,{pack})\n" + result + "#pragma pack(pop)\n"
        return result

    def directive(self):
        token = self.here
        self.require(".")
        kind = self.ident()
        if kind == "入口":
            self.set_entry(self.ident())
            if self.accept("("):
                self.require(")")
        elif kind == "有":
            name = self.ident()
            if name in self.constant_names:
                token.error("重复的预处理常量")
            self.accept("=")
            value = self.expr()
            self.declarations.append(token.mark() + f'_Static_assert(__builtin_constant_p({value}), '
                                     '"expected a constant preprocessor expression");')
            self.constant_names[name] = f"({value})"
        elif kind == "数长":
            self.require("(")
            length = self.ident()
            if length not in ("长", "短"):
                token.error("数长需要长或短")
            self.types["整数"] = "i16" if length == "短" else "i32"
            self.require(")")
        elif kind == "结束":
            self.types["整数"] = "i32"
            self.constant_names.clear()
        else:
            token.error(f"裸机目标不支持预处理.{kind}")

    def set_entry(self, name):
        if self.entry is not None and self.entry != name:
            self.here.error("重复指定入口")
        self.entry = name

    def declaration(self):
        start = self.here
        if self.accept(";"):
            return
        if self.accept("模块"):
            self.ident()
            self.require(";")
            return
        if self.accept("预处理"):
            self.directive()
            return
        if self.accept("编译期断言"):
            self.declarations.append(start.mark() + self.assertion())
            return
        flags = set()
        params = {}
        while self.word in ("原生", "公开", "私有", "静态", "不返回", "入口", "紧凑", "裸函数",
                            "中断", "段", "调用约定", "外部", "对齐", "导出"):
            key = self.take().text
            if key in flags:
                start.error(f"重复属性 {key}")
            flags.add(key)
            if key in ("段", "调用约定", "外部", "对齐", "导出"):
                self.require("(")
                if key == "对齐":
                    params[key] = self.number()
                    if params[key] not in (1, 2, 4, 8, 16, 32, 64, 128, 256, 512, 1024, 2048, 4096):
                        start.error("无效对齐")
                else:
                    params[key] = self.string() if self.here.kind == 3 else self.ident()
                self.require(")")
        if self.accept("C结构"):
            if flags - {"紧凑", "对齐", "公开", "原生"} or {"紧凑", "对齐"} <= flags:
                start.error("结构属性冲突")
            pack = 1 if "紧凑" in flags else params.get("对齐")
            if pack and pack > 16:
                start.error("结构打包上限为 16")
            self.declarations.append(start.mark() + self.structure(pack))
            return
        attr = ""
        if "段" in flags:
            section = params["段"]
            if not re.fullmatch(r"\.[a-zA-Z_0-9]{1,7}", section):
                start.error("段名应以点开头且不超过八个 ASCII 字节")
            attr += f'__attribute__((section("{section}"), used)) '
        if "对齐" in flags:
            attr += f'__attribute__((aligned({params["对齐"]}))) '
        if self.word in self.types or self.word in ("有", "设", "易失"):
            if flags - {"静态", "公开", "段", "对齐", "原生", "私有"}:
                start.error("无效的全局变量属性")
            self.declarations.append(start.mark() + self.variable("公开" not in flags, attr) + ";")
            self.require(";")
            return
        abi = params.get("调用约定", "win64").lower()
        if abi not in CC_ATTR:
            start.error("调用约定需要 win64、efiapi 或 sysv")
        if self.accept("函数指针"):
            name = self.ident()
            if name in self.types or flags - {"调用约定", "公开", "原生"}:
                start.error("无效的函数指针声明")
            self.require("(")
            args = []
            if not self.accept(")"):
                while True:
                    args.append(self.scalar_type())
                    if self.accept(")"):
                        break
                    self.require(",")
            self.require("->")
            result = self.scalar_type()
            self.require(";")
            self.types[name] = "fn_" + name
            self.layouts[self.types[name]] = ["fn", CC_ATTR[abi], result, args]
            self.declarations.append(start.mark() + f"typedef {result} (__attribute__(({CC_ATTR[abi]})) "
                                     f"*fn_{name})({', '.join(args) or 'void'});")
            return
        self.accept("声明")
        name = self.ident()
        if name in ("输出", "输入", "打印", "固定", "异步", "线程", "系统", "编译"):
            start.error(f"裸机目标不支持 {name}")
        if name in self.functions or name in self.types:
            start.error(f"重复定义 {name}")
        if "入口" in flags:
            self.set_entry(name)
        self.require("(")
        args = []
        types = []
        if not self.accept(")"):
            while True:
                arg = self.ident()
                self.require(":")
                kind = self.scalar_type()
                args.append(f"{kind} v_{arg}")
                types.append(kind)
                if self.accept(")"):
                    break
                self.require(",")
        result = self.scalar_type() if self.accept("->") else "i64"
        internal = "静态" in flags or "私有" in flags
        external = "外部" in flags
        interrupt = "中断" in flags
        if (internal and flags & {"入口", "外部", "导出", "公开"} or "紧凑" in flags
                or external and flags & {"导出", "入口", "段", "裸函数", "中断"}):
            start.error("函数属性冲突")
        if interrupt:
            if not self.no_fp or flags & {"调用约定", "裸函数", "不返回"}:
                start.error("中断函数需要通用寄存器模式和专用中断 ABI")
            attr += "__attribute__((interrupt)) "
        else:
            attr += f"__attribute__(({CC_ATTR[abi]})) "
        if "不返回" in flags:
            attr += "__attribute__((noreturn)) "
        self.naked = "裸函数" in flags
        if self.naked:
            attr += "__attribute__((naked)) "
        export = params.get("导出", params.get("外部", symbol(name)))
        if not re.fullmatch("[a-zA-Z_][a-zA-Z_0-9]*", export):
            start.error(f"需要 ASCII 外部符号名: {export}")
        if external:
            if export.startswith(("__imp_", "__atl_", "atl_", "rt_gc_", "rt_mm_")):
                start.error("裸机目标不允许导入宿主运行时")
            self.externals.add(export)
        if internal:
            self.local_functions.add(name)
        if any(fn.export == export for fn in self.functions.values()):
            start.error(f"重复外部符号 {export}")
        self.functions[name] = Signature(name, export, result, tuple(types), abi, external, interrupt)
        storage = "static " if internal else "extern " if external else ""
        signature = f"{storage}{attr}{result} v_{name}({', '.join(args) or 'void'})"
        self.prototypes.append(start.mark() + signature + f' __asm__("{export}");')
        if external:
            self.require(";")
        else:
            self.bodies.append(start.mark() + signature + self.block())
        self.naked = False

    def parse(self):
        while self.here.kind:
            self.declaration()
        heads = [f"typedef struct {n} {n};" for n in self.structs.values()]
        if self.uses_float:
            heads.append("__declspec(selectany) int _fltused = 0;")
        return "\n".join(heads + self.declarations + self.prototypes + self.bodies)
