"""Native static-number contracts. Run with python tests_engineering/static_numeric.py <compiler>."""
import subprocess
import sys
import unittest

import language_next as api


class StaticNumeric(unittest.TestCase):
    setUp = api.Language.setUp
    source = api.Language.source
    compile = api.Language.compile
    output = api.Language.output
    check = api.Language.check

    def native(self, code, expected, *flags):
        path = self.source(code)
        self.compile(path, *flags)
        self.assertEqual(self.output(path), expected)
        return subprocess.check_output([api.CC, path, *flags], timeout=30).decode()

    def test_compile_time(self):
        for code in (
            "整数 a=2147483647+1;",
            "开始(){整数 x=0;x=65536*32768;}",
            "预处理.数长(短)\n开始(){整数 x=0;x=-32768-1;}",
            '开始(){字符串 s="x";整数 n=s;}',
            '开始(){整数 n=0;浮数 x=1;n=x+2;}',
            '开始(){浮点数 x=0;字符串 s="bad";x=s;}',
            "开始(){整数 n=2>1;}",
            "预处理.ATM(2)\n开始(){整数 x=2147483647+1;整数 y=2*3;}",
        ):
            with self.subTest(code=code):
                self.compile(self.source(code), ok=False)

    def test_domains(self):
        asm = self.native(
            "开始(){整数 a=9,b=a,c=b&15;浮点数 f=c;f+=1.25;f*=2;输出(a,b,c,f);}",
            ["9 9 9 20.500000"])
        self.assertNotIn("call atl_checked_value", asm)
        self.assertNotIn("call atl_static_error", asm)
        self.assertIn("cvtsi2sd", asm)
        self.assertIn("mulsd", asm)

    def test_integer_writes(self):
        self.check("开始(){整数 a=7;整数 b=a++;整数 c=++a;"
                   "a*=5;a-=1;a/=2;a%=9;a<<=2;a>>=1;a|=1;a^=2;a&=7;"
                   "输出(a,b,c);}", ["3 7 9"])

    def test_float_writes(self):
        self.check("开始(){浮数 x=2.5;浮点数 a=x++;浮数 b=--x;"
                   "x/=2;x-=1;输出(a,b,x);}", ["2.500000 2.500000 0.250000"])

    def test_dynamic_values(self):
        self.check('id(v){返回 v;} 开始(){整数 i=id(3);浮数 x=id(1);'
                   '尝试{i=id(2147483648);}捕获(e){输出(i);};'
                   '尝试{i=id(1.5);}捕获(e){输出(i);};'
                   '尝试{x=id("bad");}捕获(e){输出(x);};'
                   'x=id(9);输出(i,x);}', ["3", "3", "1.000000", "3 9.000000"])

    def test_pointer(self):
        self.check('开始(){整数 n=2;浮数 f=1;设 p=&n,q=&f;n+=3;*p=7;*q=2;'
                   '尝试{*p=2147483648;}捕获(e){输出(n);};'
                   '输出(n,*p,f,*q);}', ["7", "7 7 2.000000 2.000000"])

    def test_input_and_capture(self):
        path = self.source("开始(){整数 n=1;浮数 x=0;输入(&n,&x);"
                           "设 task=异步{返回 n+x;};输出(等待 任务(task),n,x);}")
        self.compile(path)
        self.assertEqual(self.output(path, b"9 1.5\n"), ["10.500000 9 1.500000"])

    def test_atomic(self):
        self.check("预处理.数长(短)\n整数 g=32766;开始(){整数 a=-32768;"
                   "原子.增加(g);尝试{原子.增加(g);}捕获(e){输出(g);};"
                   "尝试{原子.减少(a);}捕获(e){输出(a);};}", ["32767", "-32768"])

    def test_static_comparison(self):
        asm = self.native('开始(){浮数 x=1.5,y=2;整数 i=1;'
                          '如果(x>i)输出("gt");如果(x<=y)输出("le");'
                          '如果(y==2)输出("eq");如果(x!=y)输出("ne");'
                          '如果(x>=y)输出("bad");如果(y<x)输出("bad");}',
                          ["gt", "le", "eq", "ne"])
        self.assertIn("comisd xmm1, xmm0", asm)

    def test_counter_guard(self):
        asm = self.native("开始(){整数 n=100,s=0;循环(整数 i=0;i<n;i++){s+=i;};输出(i,s);}",
                          ["100 4950"])
        self.assertIn("proven static counter", asm)
        self.assertIn("static i32 range", asm)
        self.assertNotIn("call atl_checked_value", asm)

    def test_runtime_bound(self):
        asm = self.native(
            "F(v){整数 n=v,s=3;浮数 x=1.5,y=2;"
            "循环(整数 i=0;i<n;i++){s+=i&7;};"
            "循环(整数 j=0;j<n;j++){x+=0.25;y+=1.5;};"
            "输出(i,j,s,x,y);}开始(){F(-1);F(7);F(10);F(19);}",
            [f"{n} {n} {3+sum(i & 7 for i in range(n))} {1.5+n/4:.6f} {2+n*1.5:.6f}"
             for n in (0, 7, 10, 19)])
        self.assertIn("invariant static bound", asm)
        self.assertIn("addpd xmm2", asm)
        self.assertIn("paddq xmm0", asm)

    def test_mutable_bound(self):
        asm = self.native(
            "开始(){整数 n=10;循环(整数 i=0;i<n;i++){n-=1;};输出(i,n);}",
            ["5 5"])
        self.assertNotIn("invariant static bound", asm)

    def test_static_tasks(self):
        path = self.source("预处理.ATM+(c:2)\n开始(){浮数 x=1.5;整数 n=9;"
                           "浮数 a=n+x;浮数 b=x*2;输出(a,b);}")
        build = self.compile(path, "-A")
        self.assertIn("自动任务=2", build.stderr.decode())
        self.assertEqual(self.output(path), ["10.500000 3.000000"])

    def test_typed_return_and_mutation(self):
        code = ("F(){整数 a=3;a=a+a++;返回 a;}"
                "开始(){整数 n=F();浮点数 b=n+0.5;输出(n,b);}")
        for flags in ((), ("-pro",), ("-Flash=3",), ("-gc",)):
            with self.subTest(flags=flags):
                self.check(code, ["6 6.500000"], *flags)

    def test_overflow_preserves_value(self):
        for width, lo, hi in (("短", -32768, 32767), ("长", -2147483648, 2147483647)):
            with self.subTest(width=width):
                self.check(f"预处理.数长({width})\n开始(){{整数 x={hi},y={lo};"
                           "尝试{++x;}捕获(e){输出(x);};"
                           "尝试{y-=1;}捕获(e){输出(y);};"
                           "尝试{x=x*2;}捕获(e){输出(x);};"
                           "尝试{y=-y;}捕获(e){输出(y);};}",
                           [str(hi), str(lo), str(hi), str(lo)])

    def test_globals(self):
        asm = self.native("整数 n=7;浮数 x=3; F(){n++;x=x+n;返回 n;}"
                          "开始(){设 t=F();n*=3;x/=2;输出(n,x,t);}",
                          ["24 5.500000 8"])
        self.assertIn("static numeric global", asm)

    def test_integer_simd(self):
        asm = self.native("开始(){整数 s=-9;循环(整数 i=0;i<1001;i++){s+=(i&15);};"
                          "整数 r=1;循环(设 j=0;j<100;j++){r=r+j;};输出(s,i,r,j);}",
                          [f"{sum(i & 15 for i in range(1001))-9} 1001 4951 100"])
        self.assertIn("paddq xmm0", asm)
        self.assertIn("pand xmm4", asm)
        self.assertIn("scalar tail", asm)

    def test_checked_reduction(self):
        asm = self.native("预处理.数长(短)\n开始(){整数 s=32760;"
                          "尝试{循环(整数 i=0;i<17;i++){s+=i;};}"
                          "捕获(e){输出(s,i);};}", ["32766 4"])
        self.assertIn("static reduction bound", asm)
        self.assertIn("call atl_static_error", asm)

    def test_double_simd(self):
        asm = self.native("开始(){浮数 a=0.5,b=2;循环(整数 i=0;i<31;i++){a+=0.25;b=b+2.0;};"
                          "输出(a,b,i);}", ["8.250000 64.000000 31"])
        self.assertIn("addpd xmm2, xmm3", asm)
        self.assertNotIn("call atl_checked_value", asm)
        self.assertNotIn("call atl_add", asm)

    def test_dependent_and_short_counter(self):
        asm = self.native("预处理.数长(短)\n开始(){浮数 a=1,b=0;"
                          "循环(整数 i=0;i<10;i++){a+=1.0;b+=a;};输出(a,b,i);"
                          "尝试{循环(整数 j=0;j<32768;j++){a+=1.0;};}"
                          "捕获(e){输出(a,j);};}", ["11.000000 65.000000 10", "32779.000000 32767"])
        self.assertNotIn("addpd xmm2", asm)

    def test_broadcast(self):
        code = ("预处理.ATM(4)\n开始(){整数 n=65537,k=-3;数组 a[n];数组 dst[n];"
                "循环(整数 i=0;i<n;i++){a[i]=i-2;};"
                "循环(整数 j=0;j<n;j++){dst[j]=k*a[j];};"
                "设 r=向量分配();输出(dst[0],dst[65536],j,r[0],r[1]);"
                "循环(整数 t=0;t<n;t++){dst[t]=dst[t]-k;};输出(dst[0],dst[65536],t);}")
        path = self.source(code)
        build = self.compile(path, "-A")
        self.assertIn("静态广播=2", build.stderr.decode())
        self.assertEqual(self.output(path), ["6 -196602 65537 65537 0", "9 -196599 65537"])

    def test_atm_counter_overflow(self):
        code = ("预处理.ATM(4)\n预处理.数长(短)\n开始(){设 n=65537;整数 k=2;"
                "整数 i=0;数组 a[n];数组 b[n];尝试{循环(i=0;i<n;i++){b[i]=a[i]+k;};}"
                "捕获(e){输出(i,b[32767],b[32768]);};}")
        path = self.source(code)
        build = self.compile(path, "-A")
        self.assertIn("静态广播=0", build.stderr.decode())
        self.assertEqual(self.output(path), ["32767 2 0"])

    def test_asm_encoding(self):
        path = self.root / "ops.asm"
        path.write_text("section .text\nglobal ops\nops:\nmovsxd rcx, eax\nmovsxd r9, r8d\n"
                        "paddq xmm0, xmm4\npand xmm4, xmm3\naddpd xmm8, xmm1\n"
                        "unpcklpd xmm1, xmm2\nunpckhpd xmm2, xmm2\nret\n", encoding="ascii")
        out = path.with_suffix(".obj")
        subprocess.run([api.CC, "-obj", path, f"-out={out}"], check=True, timeout=20)
        self.assertIn(bytes.fromhex("48 63 c8 4d 63 c8 66 0f d4 c4 66 0f db e3 "
                                    "66 44 0f 58 c1 66 0f 14 ca 66 0f 15 d2 c3"), out.read_bytes())


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0], *sys.argv[2:]], verbosity=2)
