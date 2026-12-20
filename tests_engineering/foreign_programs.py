"""Smoke-test available source-language tools without altering system configuration."""
from pathlib import Path
import json
import os
import subprocess
import sys
import tempfile

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "工具"))
from at_interop import tool as find_tool


PROGRAMS = {
    "py": ("python", "import sys\nprint(int(sys.argv[1])+1)"),
    "c": ("gcc", '#include <stdio.h>\n#include <stdlib.h>\n'
                 'int main(int n,char **v){printf("%d\\n",atoi(v[1])+1);return 0;}'),
    "cpp": ("g++", '#include <iostream>\n#include <cstdlib>\n'
                   'int main(int n,char **v){std::cout << atoi(v[1])+1 << "\\n";}'),
    "cs": ("dotnet", 'class Example{static void Main(string[] v){'
                     'System.Console.WriteLine(int.Parse(v[0])+1);}}'),
    "java": ("java", "class Example{public static void main(String[] v){"
                     "System.out.println(Integer.parseInt(v[0])+1);}}"),
    "go": ("go", 'package main\nimport ("fmt"; "os"; "strconv")\n'
                 'func main(){n,_:=strconv.Atoi(os.Args[1]); fmt.Println(n+1)}'),
    "R": ("Rscript", "cat(as.numeric(commandArgs(trailingOnly=TRUE)[1])+1)"),
}
FUNCTIONS = {
    "py": "def Add(a,b): return a+b",
    "c": "int Add(int a,int b){return a+b;}",
    "cpp": "long Add(int a,int b){return a+b;}",
    "cs": "class Example{public static int Add(int a,int b){return a+b;}}",
    "java": "class Example{public static int Add(int a,int b){return a+b;}}",
    "go": "package main\nfunc Add(a,b int) int {return a+b}",
    "R": "Add <- function(a,b) a+b",
}


def main():
    compiler = Path(sys.argv[1]).resolve() if len(sys.argv) > 1 else None
    adapter = (compiler.parent if compiler else Path.cwd()) / "工具/at_interop.py"
    with tempfile.TemporaryDirectory(dir=".") as folder:
        for ext, (tool, source) in PROGRAMS.items():
            try:
                if ext == "cs":
                    framework = Path(os.environ.get("SystemRoot", "C:/Windows")) / "Microsoft.NET"
                    if not (framework / "Framework64/v4.0.30319/csc.exe").is_file():
                        find_tool(tool, "csc")
                else:
                    find_tool(tool)
            except RuntimeError:
                print("SKIP", ext)
                continue
            path = Path(folder) / ("Example." + ext)
            path.write_text(source, encoding="utf8")
            output = subprocess.check_output([sys.executable, adapter, path, "41"], timeout=120)
            if output.strip() != b"42":
                raise AssertionError((ext, output))
            path.write_text(FUNCTIONS[ext], encoding="utf8")
            exchange = Path(folder) / "data.json"
            exchange.write_text("[40,2]", encoding="utf8")
            subprocess.run([sys.executable, adapter, "--function", path, "Add",
                            exchange], timeout=120, check=True)
            if json.loads(exchange.read_text(encoding="utf8")) != [42]:
                raise AssertionError((ext, exchange.read_bytes()))
            if compiler:
                source = path.with_suffix(".at")
                source.write_text(f'编译.导入("{path.name}"); 接口.*; '
                                  '输出(接口.Add(17,24)+1);', encoding="utf8")
                subprocess.run([compiler, "-exe", source], timeout=60, check=True)
                output = subprocess.check_output([source.with_suffix(".exe").resolve()],
                                                 cwd=folder, timeout=120)
                if output.strip() != b"42":
                    raise AssertionError((ext, output))
            print("PASS program + function", ext, flush=True)


if __name__ == "__main__":
    main()
