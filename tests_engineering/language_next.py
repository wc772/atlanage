"""Run with python tests_engineering/language_next.py <compiler.exe>."""
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

CC = Path(sys.argv[1]).resolve()


class Language(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(dir=".")
        self.addCleanup(folder.cleanup)
        self.root = Path(folder.name)

    def source(self, text, name="main"):
        path = self.root / (name + ".at")
        path.write_text(text, encoding="utf8")
        return path

    def compile(self, path, *flags, ok=True):
        result = subprocess.run([CC, "-exe", str(path), *flags],
                                timeout=20, capture_output=True)
        self.assertEqual(result.returncode, 0 if ok else 1,
                         result.stderr.decode("utf8", "replace")[:500])
        return result

    def output(self, path, data=b""):
        p = subprocess.run([path.with_suffix(".exe")], input=data, timeout=6,
                           capture_output=True)
        self.assertEqual(p.returncode, 0, p.stderr)
        return p.stdout.decode("utf8").splitlines()

    def check(self, text, expected, *flags):
        path = self.source(text)
        self.compile(path, *flags)
        self.assertEqual(self.output(path), expected)

    def test_static(self):
        self.check('有 整数 a=3; 浮数 b=4.12; 字符串 c="a"; 输出(a,b,c+a);',
                   ["3 4.120000 a3"])

    def test_types(self):
        self.check('预处理.整数(a=4,b=7,c=3)\n预处理.浮数(d=4.12)\n'
                   '预处理.字符(f="a",g=b)\n输出(a,b,c,d,f+g);', ["4 7 3 4.120000 a7"])

    def test_precision(self):
        self.check("预处理.浮点数长(2)\n输出(4.12);\n预处理.结束\n输出(4.12);",
                   ["4.12", "4.120000"])

    def test_limits(self):
        self.check("预处理.数长(短)\n整数 a=-32768,b=32767; 输出(a,b);",
                   ["-32768 32767"])
        for value in ("32768", "-32769", '"abc"'):
            self.compile(self.source(f"预处理.数长(短)\n整数 a={value};"), ok=False)

    def test_macro(self):
        self.check('预处理.函数 AREA(r) r*r\n输出(AREA(1+2),"AREA(7)");', ["9 AREA(7)"])

    def test_input(self):
        path = self.source('设 x,y,z; 输入("n=", &x,&y,&z); 输出(x+y,z);')
        self.compile(path)
        self.assertEqual(self.output(path, b"3, 4 test\n"), ["n=7 test"])
        self.assertEqual(self.output(path, b"\xef\xbb\xbf-3,-8 test\r\n"), ["n=-11 test"])
        self.assertEqual(self.output(path, b"\xef\xbb\xbf"*2 + b"-3,-8 test\r\n"),
                         ["n=-11 test"])
        self.assertEqual(self.output(path, b"3\r\n4\ntest"), ["n=7 test"])
        path = self.source('设 a,b; 输入(&a); 输入(&b); 输出(a+b);')
        self.compile(path)
        self.assertEqual(self.output(path, b"20\n22\n"), ["42"])

    def test_jump(self):
        self.check('来到 这; 输出(1); 这: 输出(2);', ["2"])
        self.compile(self.source('来到 缺失;'), ok=False)

    def test_arrays(self):
        self.check('设 n=4; 数组 a[n]=[1,2]; 组集 b[3]={7}; 输出(a[0],a[3],b[0],b[2]);',
                   ["1 0 7 0"])

    def test_network_encoding(self):
        self.check('导入.文件("../标准库/网络.at");\n'
                   '输出(网络查询串(["q","a"],["中 文","a&b"]));',
                   ["q=%E4%B8%AD%20%E6%96%87&a=a%26b"])

    def test_manual_memory(self):
        self.check('导入.文件("../标准库/手动内存.at");\n'
                   '创建 手动内存块:m(4); m.写(3,199); m.调整(16); 输出(m.读(3));'
                   '尝试{m.读(16);}捕获(err){输出("bounds");};'
                   '输出(m.释放()); 输出(m.释放());'
                   '尝试{m.读(0);}捕获(err){输出("released");};',
                   ["199", "bounds", "true", "false", "released"])

    def test_records(self):
        dest = (self.root / "records.txt").as_posix()
        self.check('导入.文件("../标准库/文件流.at");\n'
                   f'设 path="{dest}"; 写入记录流(path,["中:文","a\\nb","",42]);'
                   '设 values=读取记录流(path); 输出(values.个数(),values[0],values[3]);'
                   '输出(values[1]);', ["4 中:文 42", "a", "b"])

    def test_conditional(self):
        self.check("预处理.整数(a=1)\n预处理.如果(a>0): a=7\n输出(a);", ["7"])

    def test_atm(self):
        for directive, flags in [("预处理.ATM(2)", []), ("", ["-ATM<2,30>"]),
                                 ("预处理.ATM+(c:2,20;g:20)", []),
                                 ("", ["-ATM+:", "C(2,20)", "G(20)"])]:
            with self.subTest(directive=directive, flags=flags):
                self.check(directive + "\n输出(42);", ["42"], *flags)

    def test_conflicts(self):
        for flag in ("-ATM<0>", "-ATM<2,101>", "-ATM+"):
            self.compile(self.source("预处理.ATM(2)\n输出(0);"), flag, ok=False)
        self.compile(self.source('进程.创建("a");'), "-ATM", ok=False)

    def test_automatic_tasks(self):
        path = self.source("预处理.ATM(2)\n平方(x){返回 x*x;}\n"
                           "开始(){设 a=平方(7); 设 b=平方(9); 输出(a+b);}")
        self.compile(path)
        self.assertEqual(self.output(path), ["130"])
        asm = subprocess.check_output([CC, path], timeout=10)
        self.assertEqual(asm.count(b"call atl_task_spawn"), 2)
        self.assertEqual(asm.count(b"call atl_task_wait"), 2)
        self.assertIn(b"__atl_task_0:", asm)
        self.assertIn(b"__atl_task_1:", asm)
        self.assertNotIn(b"__atl_task_2:", asm)

    def test_dependent(self):
        path = self.source("预处理.ATM(2)\n开始(){设 a=2*3; 设 b=a+1; 输出(b);}")
        self.compile(path)
        self.assertEqual(self.output(path), ["7"])
        asm = subprocess.check_output([CC, path], timeout=10)
        self.assertNotIn(b"call atl_task_spawn", asm)

    def test_merge(self):
        a = self.source("加(a,b){ 返回 a+b; }", "计算")
        b = self.source("开始(){ 输出(加(3,4)); }", "入口")
        self.compile(f"{a},{b}")
        self.assertEqual(self.output(a), ["7"])
        self.assertFalse(b.with_suffix(".exe").exists())

    def test_external(self):
        (self.root / "示例.py").write_text(
            'import sys\nprint(int(sys.argv[1])+int(sys.argv[2]))\n', encoding="utf8")
        self.check('编译.导入("示例.py"); 接口.调用(2,5){ 输出("ok"); };', ["7", "ok"])

    def test_parallel(self):
        a = self.source("输出(11);", "甲")
        b = self.source("输出(22);", "乙")
        self.compile(f"{a};{b}")
        self.assertEqual(self.output(a), ["11"])
        self.assertEqual(self.output(b), ["22"])


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0], *sys.argv[2:]], verbosity=2)
