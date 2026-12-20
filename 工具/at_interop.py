"""Run trusted foreign programs or named functions without a shell."""
import json
import os
from pathlib import Path
import re
import runpy
import shutil
import subprocess
import sys
import tempfile


def tool(*names):
    for name in names:
        found = shutil.which(name)
        if found:
            return found
        if os.name == "nt" and name in ("go", "Rscript"):
            programs = Path(os.environ.get("ProgramFiles", "C:/Program Files"))
            if name == "go":
                candidates = [programs / "Go/bin/go.exe", *sorted(
                    (Path.home() / "sdk").glob("go*/bin/go.exe"), reverse=True)]
            else:
                candidates = sorted((programs / "R").glob("R-*/bin/Rscript.exe"),
                                    reverse=True)
            for candidate in candidates:
                if candidate.is_file():
                    return str(candidate)
    raise RuntimeError("missing tool: " + " / ".join(names))


def command(src, work, entry=None):
    suffix = src.suffix.lower()
    if suffix == ".py":
        return [sys.executable, str(src)]
    if suffix == ".r":
        return [tool("Rscript"), str(src)]
    if suffix == ".java":
        return [tool("java"), str(src)]
    if suffix == ".go":
        return [tool("go"), "run", str(src)]
    binary = work / ("program.exe" if os.name == "nt" else "program")
    if suffix in (".c", ".cc", ".cpp", ".cxx"):
        compiler = tool("gcc", "clang") if suffix == ".c" else tool("g++", "clang++")
        subprocess.run([compiler, "-O2", str(src), "-o", str(binary)], check=True)
        return [str(binary)]
    if suffix == ".cs":
        dotnet = shutil.which("dotnet")
        sdks = (subprocess.check_output([dotnet, "--list-sdks"], text=True).splitlines()
                if dotnet else [])
        if not sdks:
            framework = Path(os.environ.get("SystemRoot", "C:/Windows")) / "Microsoft.NET"
            csc = framework / "Framework64" / "v4.0.30319" / "csc.exe"
            compiler = str(csc) if csc.is_file() else tool("csc")
            extra = ["/main:AtlCall", str(entry)] if entry else []
            subprocess.run([compiler, "/nologo", f"/out:{binary}", str(src), *extra],
                           check=True)
            return [str(binary)]
        major = max(int(line.split(".")[0]) for line in sdks)
        project = work / "foreign.csproj"
        project.write_text(
            '<Project Sdk="Microsoft.NET.Sdk"><PropertyGroup>'
            '<OutputType>Exe</OutputType><ImplicitUsings>enable</ImplicitUsings>'
            + ('<StartupObject>AtlCall</StartupObject>' if entry else '') +
            f'<TargetFramework>net{major}.0</TargetFramework>'
            '</PropertyGroup></Project>', encoding="utf8")
        shutil.copyfile(src, work / "Program.cs")
        subprocess.run([dotnet, "build", str(project), "--nologo", "-v:q",
                        "-p:NuGetAudit=false", "-o", str(work / "out")], check=True)
        return [dotnet, str(work / "out" / "foreign.dll")]
    raise ValueError(f"unsupported source type: {suffix}")


def name_of(value):
    if not re.fullmatch(r"[A-Za-z_][A-Za-z_0-9]*", value):
        raise ValueError(f"invalid external identifier: {value!r}")
    return value


def scalar(value, index, lang):
    """Emit only fixed literals and argument references, never source from strings."""
    if isinstance(value, str):
        if lang == ".r":
            return f"args[[{index + 1}]]"
        if lang == ".go":
            return f"os.Args[{index + 1}]"
        if lang in (".cs", ".java"):
            return f"a[{index}]"
        return f"a[{index + 1}]"
    if type(value) is bool:
        return str(value).upper() if lang == ".r" else str(value).lower()
    if type(value) not in (int, float):
        raise ValueError("compiled functions require scalar arguments")
    literal = json.dumps(value, allow_nan=False)
    if type(value) is int and lang in (".java", ".cs") and not -(2**31) <= value < 2**31:
        literal += "L"
    return literal


def function_command(src, name, args, work):
    lang = src.suffix.lower()
    params = ", ".join(scalar(v, i, lang) for i, v in enumerate(args))
    call = f"{name_of(name)}({params})"
    if lang in (".cpp", ".cxx", ".cc", ".c"):
        wrapper = work / ("call.c" if lang == ".c" else "call.cpp")
        binary = work / ("call.exe" if os.name == "nt" else "call")
        if lang == ".c":
            compiler = tool("gcc", "clang")
            code = r'''#undef main
#include <stdio.h>
#include <stdbool.h>
static void atl_s(const char *s){printf("\n@atl:s%s",s ? s : "");}
static void atl_i(long long n){printf("\n@atl:j%lld",n);}
static void atl_f(double n){printf("\n@atl:j%.17g",n);}
static void atl_b(bool n){printf("\n@atl:j%s",n ? "true" : "false");}
int main(int n,char **a){
    _Generic((CALL),char*:atl_s,const char*:atl_s,float:atl_f,double:atl_f,
             _Bool:atl_b,default:atl_i)(CALL); return 0;
}'''
        else:
            compiler = tool("g++", "clang++")
            code = r'''#undef main
#include <iostream>
#include <iomanip>
#include <type_traits>
int main(int n,char **a){
    auto v=CALL;
    std::cout << "\n@atl:" << (std::is_arithmetic<decltype(v)>::value?'j':'s')
              << std::boolalpha << std::setprecision(17) << v;
}'''
        wrapper.write_text(code.replace("CALL", call), encoding="utf8")
        subprocess.run([compiler, "-Dmain=atl_original_main", "-include", str(src),
                        str(wrapper), "-o", str(binary)], check=True)
        return [str(binary)]
    if lang in (".java", ".cs"):
        expr = f"{name_of(src.stem)}.{call}"
        if lang == ".java":
            wrapper = work / "AtlCall.java"
            wrapper.write_text('class AtlCall { public static void main(String[] a) throws Exception {'
                               f'Object v={expr};'
                               'System.out.print("\\n@atl:" + ((v instanceof String || v instanceof Character)'
                               '?"s":"j") + v); }}', encoding="utf8")
            subprocess.run([tool("javac"), "-encoding", "UTF-8", "-d", str(work),
                            str(src), str(wrapper)], check=True)
            return [tool("java"), "-Dfile.encoding=UTF-8", "-cp", str(work), "AtlCall"]
        wrapper = work / "AtlCall.cs"
        wrapper.write_text('using System; using System.Globalization; class AtlCall {'
                           'public static void Main(string[] a) {'
                           'Console.OutputEncoding=new System.Text.UTF8Encoding(false);'
                           f'object v={expr};'
                           'Console.Write("\\n@atl:" + ((v is string || v is char)?"s":"j") + '
                           '(v==null?"null":v is bool? v.ToString().ToLowerInvariant():'
                           ' Convert.ToString(v,CultureInfo.InvariantCulture))); }}', encoding="utf8")
        return command(src, work, wrapper)
    if lang == ".go":
        original = work / "source.go"
        shutil.copyfile(src, original)
        wrapper = work / "call.go"
        wrapper.write_text('package main\nimport ("fmt";"os";"encoding/json")\n'
                           f'func main(){{_ = os.Args; v,err:=json.Marshal({call});'
                           'if err!=nil{panic(err)};fmt.Printf("\\n@atl:j%s",v)}', encoding="utf8")
        return [tool("go"), "run", str(original), str(wrapper)]
    if lang == ".r":
        wrapper = work / "call.R"
        wrapper.write_text('argv <- commandArgs(trailingOnly=TRUE)\nsource(argv[[1]])\n'
                           f'args <- argv[-1]\nv <- {call}\n'
                           'stopifnot(length(v)==1,!is.na(v))\n'
                           'cat("\\n@atl:", if(is.character(v)) "s" else "j",'
                           ' if(is.logical(v)) tolower(as.character(v)) else'
                           ' format(v, digits=17, trim=TRUE), sep="")', encoding="utf8")
        return [tool("Rscript"), "--vanilla", str(wrapper), str(src)]
    raise ValueError(f"unsupported function source: {lang}")


def call_function(src, name, args, work):
    if src.suffix.lower() == ".py":
        if not name.isidentifier() or name.startswith("__"):
            raise ValueError("invalid Python function name")
        sys.path.insert(0, str(src.parent))
        try:
            function = runpy.run_path(str(src)).get(name)
            if not callable(function):
                raise ValueError(f"missing function: {name}")
            return function(*args)
        finally:
            sys.path.pop(0)
    command_line = function_command(src, name, args, work)
    data = subprocess.check_output(command_line + [str(a) for a in args])
    prefix, sep, value = data.rpartition(b"\n@atl:")
    if not sep or value[:1] not in (b"j", b"s"):
        raise ValueError("missing return value")
    if prefix.rstrip(b"\r"):
        sys.stdout.buffer.write(prefix.removesuffix(b"\r"))
    text = value[1:].decode("utf8")
    return json.loads(text) if value.startswith(b"j") else text


def main(args):
    if not args:
        raise ValueError("missing source file")
    with tempfile.TemporaryDirectory(prefix="atl-foreign-") as tmp:
        if args[0] == "--function":
            _, filename, name, path = args
            src = Path(filename).resolve(strict=True)
            exchange = Path(path).resolve(strict=True)
            params = json.loads(exchange.read_text(encoding="utf-8-sig"))
            if not isinstance(params, list):
                raise ValueError("function parameters must be an array")
            result = call_function(src, name, params, Path(tmp))
            exchange.write_text(json.dumps([result], ensure_ascii=False, allow_nan=False),
                                encoding="utf8")
            return 0
        src = Path(args[0]).resolve(strict=True)
        argv = command(src, Path(tmp))
        return subprocess.run(argv + args[1:]).returncode


if __name__ == "__main__":
    try:
        sys.exit(main(sys.argv[1:]))
    except (OSError, RuntimeError, ValueError, subprocess.CalledProcessError) as error:
        print(f"[interop] {error}", file=sys.stderr)
        sys.exit(1)
