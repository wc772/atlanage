"""Extra native contracts: python tests_engineering/compiler_depth.py <compiler>."""
import http.server
import shutil
import subprocess
import sys
import threading
import unittest
from pathlib import Path

import language_next as api


class Depth(unittest.TestCase):
    setUp = api.Language.setUp
    source = api.Language.source
    compile = api.Language.compile
    output = api.Language.output
    check = api.Language.check

    def test_nested(self):
        self.check("预处理.浮点数长(2)\n预处理.有 count 3\n"
                   "预处理.如果(count>2): 预处理.浮点数长(1)\n"
                   "输出(4.125);\n预处理.结束\n输出(4.12,count);\n"
                   "预处理.结束\n输出(4.12);", ["4.1", "4.12 3", "4.120000"])

    def test_block_binding(self):
        self.check("开始(){设 n=2; 如果(真){设 n=3;} 输出(n);}", ["3"])
        self.check("开始(){整数 n=2; 如果(真){整数 n=3; 输出(n);} 输出(n);}", ["3", "2"])
        self.check('开始(){有 n=2; 如果(真){设 n=3; 输出(n);} 输出(n);}', ["3", "2"])
        self.check('有 整数 n=2+1;\n预处理.如果(n==3): 输出(n)\n', ["3"])
        self.check('预处理.有 n 2\nF(){设 n=3; 输出(n);} 开始(){F(); 输出(n);}', ["3", "2"])

    def test_dangling_ref(self):
        for text in ("F(){设 x=2; 设 p=&x; 返回 p;}",
                     "F(){设 x=2; 设 p=&x; 设 q=p; 返回 [q];}",
                     "设 p; F(){设 x=2; p=&x;}"):
            self.compile(self.source(text), ok=False)
        self.check('设 p=空; 尝试{输出(*p);}捕获(e){输出("read");};'
                   '尝试{*p=2;}捕获(e){输出("write");};', ["read", "write"])

    def test_inner(self):
        self.check("预处理.浮点数长(2)\n开始(){\n预处理.浮点数长(3)\n"
                   "输出(4.12);\n预处理.结束\n输出(4.12);\n}", ["4.120", "4.12"])

    def test_named_entry(self):
        self.check("设 n=2+3; 类 Example{公开: 声明 运行(){输出(0);};};"
                   "输出(9); 开始(){输出(n);}", ["5"])
        self.check("预处理.入口 MyMain()\n输出(1); 开始(){输出(2);} MyMain(){输出(3);}",
                   ["3"])

    def test_rollback(self):
        self.check("预处理.有 n 3\n预处理.浮点数长(n)\n"
                   "预处理.如果(n*2<3): 不存在(1)\n输出(n,4.12);", ["3 4.120000"])
        self.compile(self.source("预处理.有 a 1\n预处理.结束\n输出(a);"), ok=False)

    def test_macro_scope(self):
        self.check("预处理.函数 Add(x,y) (x)+(y)\n预处理.函数 Sq(x) x*x\n"
                   "输出(Sq(Add(1,2)));", ["9"])
        self.compile(self.source("预处理.函数 Bad(x) Bad(x)\n输出(Bad(3));"), ok=False)

    def test_static_literals(self):
        for code in ("整数 n=1; n=1.5;", '字符串 n="a"; n=1;',
                     "浮数 x=0; x=\"x\";", "有 a=3; 设 p=&a;",
                     "整数 a=0; a=2147483648;", "预处理.数长(短)\n整数 a; a=-32769;"):
            with self.subTest(code=code):
                self.compile(self.source(code), ok=False)

    def test_dynamic_writes(self):
        self.check("预处理.数长(短)\n开始(){整数 a=32767;"
                   '尝试{a++;}捕获(e){输出("inc");};'
                   '尝试{a+=1;}捕获(e){输出("plus");};'
                   '设 x="abc"; 尝试{a=x;}捕获(e){输出("type");}; 输出(a);}',
                   ["inc", "plus", "type", "32767"])

    def test_checked_pointer(self):
        self.check("整数 a=1; 设 p=&a; *p=6;"
                   '尝试{*p="x";}捕获(e){输出("type");}; 输出(a);', ["type", "6"])

    def test_global_const_expression(self):
        self.check('有 整数 a=2+3; 设 x=5; 浮数 d=1; d=x; 输出(a,d);', ["5 5.000000"])

    def test_schedule_scope(self):
        path = self.source("预处理.ATM(2)\nF(){设 a=2*3; 设 b=4*5; 输出(a+b);}\n"
                           "预处理.结束\nG(){设 c=2*3; 设 d=4*5; 输出(c+d);}\n"
                           "开始(){F(); G();}")
        self.compile(path)
        self.assertEqual(self.output(path), ["26", "26"])
        asm = subprocess.check_output([api.CC, path], timeout=20)
        self.assertEqual(asm.count(b"call atl_task_spawn"), 2)

    def test_atm_boundaries(self):
        path = self.source("开始(){\n预处理.ATM(2)\n设 a=2*3;\n预处理.结束\n"
                           "预处理.ATM(2)\n设 b=3*4;\n输出(a,b);}")
        result = self.compile(path, "-A")
        self.assertIn("自动任务=0", result.stderr.decode())
        self.assertEqual(self.output(path), ["6 12"])

    def test_atm_branch(self):
        path = self.source("开始(){判断(2){是 2:设 a=2*3;设 b=3*4;输出(a,b);跳出;}}")
        result = self.compile(path, "-ATM<2>", "-A")
        self.assertIn("自动任务=2", result.stderr.decode())
        self.assertEqual(self.output(path), ["6 12"])

    def test_atm_async_conflict(self):
        path = self.source("设 a=异步{返回 5;};")
        result = self.compile(path, "-ATM+", ok=False)
        self.assertIn("手动异步任务互斥", result.stderr.decode())

    def test_atm_expression(self):
        path = self.source("预处理.有 half 2\n预处理.ATM(half*2,50+50)\n"
                           "F(x){返回 x*x;} G(x){返回 F(x)+1;}"
                           "开始(){设 a=G(2),b=G(3),c=G(2); 输出(a,b,c);"
                           "设 x=F(4)+G(5)+F(4); 输出(x);}")
        result = self.compile(path, "-A")
        self.assertIn("自动任务=4 结果复用=2", result.stderr.decode())
        self.assertIn("表达式分项=3", result.stderr.decode())
        self.assertEqual(self.output(path), ["5 10 5", "58"])

    def test_atm_map(self):
        path = self.source(Path("tests_engineering/atm_map.at").read_text(encoding="utf8"))
        result = self.compile(path, "-A")
        self.assertIn("映射循环=2", result.stderr.decode())
        self.assertEqual(self.output(path), ["4097 4097 0 16777217 1"])

    def test_atm_serial_dependency(self):
        path = self.source("预处理.ATM(4)\n设 n=1025; 数组 a[n];"
                           "循环(设 i=0;i<n;i++){ 如果(i>0){ a[i]=a[i-1]+1; }; };"
                           "循环(设 j=0;j<n;j++){ a[j]=a[0]+j; };"
                           "输出(a[1024],i,j);")
        result = self.compile(path, "-A")
        self.assertIn("映射循环=0", result.stderr.decode())
        self.assertEqual(self.output(path), ["1024 1025 1025"])

    def test_atm_map_exception(self):
        code = ("F(x){返回 8000/(x-512);}"
                "开始(){设 n=1024;数组 a[n];设 i=0;"
                "尝试{循环(i=0;i<n;i++){a[i]=F(i);}}"
                "捕获(e){输出(i,a[511],a[512],a[777]);}}")
        for name, flags in [("serial", []), ("parallel", ["-ATM<4>"])]:
            path = self.source(code, name)
            self.compile(path, *flags)
            self.assertEqual(self.output(path), ["512 -8000 0 0"])

    def test_atm_cpu_vector(self):
        path = self.source("预处理.ATM(4)\n设 n=65537; 数组 a[n];数组 b[n];"
                           "循环(设 k=0;k<n;k++){ a[k]=k-3; b[k]=2; };"
                           "循环(设 i=0;i<n;i=i+1){ a[i]=a[i]*b[i]; };"
                           "设 s=向量分配();输出(向量后端(),s[0],s[1],a[0],a[65536],i);")
        result = self.compile(path, "-A")
        self.assertIn("向量循环=1", result.stderr.decode())
        self.assertEqual(self.output(path), ["CPU 65537 0 -6 131066 65537"])

    def test_atm_budget(self):
        src = "开始(){输出(调度并行度());}"
        for directive, flags in [("预处理.ATM(1)", []), ("", ["-ATM<1,20>"]),
                                 ("预处理.ATM+(C:1;G:20)", [])]:
            with self.subTest(directive=directive):
                path = self.source(directive + "\n" + src)
                self.compile(path, "-A", *flags)
                p = subprocess.run([path.with_suffix(".exe")], capture_output=True, timeout=6)
                self.assertEqual(p.returncode, 0, p.stderr)
                self.assertEqual(p.stdout.strip(), b"1")
                self.assertIn(b"workers=1 active=1", p.stderr)

    def test_atm_target_share(self):
        a = self.source("开始(){输出(调度并行度());}", "第一个")
        b = self.source("开始(){输出(调度并行度());}", "第二个")
        result = self.compile(f"{a};{b}", "-ATM<2>", "-A")
        self.assertEqual(result.stderr.decode().count("编译份额=1"), 2)
        self.assertEqual(self.output(a), self.output(b))

    def test_atm_bad_configuration(self):
        for spec in ("ATM(1,)", "ATM+(c:1;g:10;g:20)", "ATM(10/0)", "ATM(3.2)",
                     "ATM+(c:1;;g:20)", "ATM(,5)", "ATM+(c:2;g:101)"):
            with self.subTest(spec=spec):
                self.compile(self.source("预处理." + spec + "\n输出(1);"), ok=False)
        self.compile(self.source("输出(1);"), "-ATM", "-ATM<4>", ok=False)

    def test_atm_waves(self):
        path = self.source("预处理.ATM(4)\nF(x){返回 x*x;}"
                           "开始(){设 a=F(3);设 b=F(a);设 c=F(a+1);"
                           "设 d=F(b);设 e=F(c);输出(a,b,c,d,e);"
                           "a=F(2);b=F(3);c=F(a);d=F(b);输出(a,b,c,d);}")
        result = self.compile(path, "-A")
        self.assertIn("自动任务=8", result.stderr.decode())
        self.assertEqual(self.output(path), ["9 81 100 6561 10000", "4 9 16 81"])

    def test_atm_scoped_workers(self):
        path = self.source("设 n=8193; 数组 a[n]; 数组 b[n];\n预处理.ATM(1)\n"
                           '设 x=向量运算(a,b,"+");设 one=向量分配();\n预处理.结束\n'
                           '预处理.ATM(4)\n设 y=向量运算(a,b,"+");设 many=向量分配();\n'
                           '预处理.结束\n设 z=向量运算(a,b,"+");设 off=向量分配();'
                           "输出(one[2],many[2],off[2]);")
        self.compile(path)
        self.assertEqual(self.output(path), ["1 2 1"])

    def test_atm_gpu_import(self):
        header = '导入.文件("标准库/GPU.at");\n'
        path = self.source(header + '输出(向量运算([1],[2],"+"));')
        self.compile(path, "-ATM+")
        self.assertEqual(self.output(path), ["[3]"])
        for command in ('GPU提交([1],[2],"+");', '线程.等待(0);', 'GPU等待(空);'):
            result = self.compile(self.source(header + command), "-ATM+", ok=False)
            self.assertIn("互斥", result.stderr.decode())

    def test_atm_gpu_failure(self):
        # 真实的分片、回收和回退代码，只把外部设备执行替换为确定性失败。
        cc = self.root / "isolated.exe"
        lib = self.root / "标准库"
        lib.mkdir()
        shutil.copy2(api.CC, cc)
        shutil.copy2(api.CC.parent / "atl_rt.obj", self.root)
        for name in ("调度.at", "向量.at"):
            shutil.copy2(api.CC.parent / "标准库" / name, lib)
        (lib / "GPU.at").write_text(
            'GPU资源(){返回 [16,1073741824,268435456,256,1,1000,32768,0,64,1];}'
            'GPU写64(p,k,v){原始写32(原始读64(p,8),k,v);}'
            'GPU读64(p,k){返回 1073741824;}'
            '__atl_gpu_session(){返回 [0,0,0,0,0,0,0,0,0,0,0,0,0,0,1,0,0];}'
            '__atl_gpu_close(s){}'
            '__atl_gpu_compute(a,b,op,s,n,budget,result){抛出 "设备故障";}', encoding="utf8")
        path = self.source(Path("tests_engineering/atm_hybrid.at").read_text(encoding="utf8"))
        subprocess.run([cc, "-exe", path], timeout=20, check=True)
        run = subprocess.run([path.with_suffix(".exe")], capture_output=True, timeout=20)
        self.assertEqual(run.returncode, 0, run.stderr)
        self.assertIn("设备故障", run.stderr.decode())
        self.assertEqual(run.stdout.decode().strip(), "CPU 131073 0 131073 true false true")

    def test_parallel_semantics(self):
        funcs = "\n".join(f"f{i}(x){{返回 x+{i};}}" for i in range(24))
        path = self.source(funcs + "\n开始(){输出(f1(4),f23(5));}")
        result = self.compile(path, "-ATM<2>", "-A")
        self.assertIn("返回类型分片=2", result.stderr.decode("utf8", "replace"))
        self.assertEqual(self.output(path), ["5 28"])

    def test_foreign_functions(self):
        (self.root / "计算 模块.py").write_text(
            'def Add(a,b): return a+b\ndef Echo(s): return s+"!"\n', encoding="utf8")
        self.check('编译.导入("计算 模块.py"); 接口.*; '
                   '设 m=接口.Add(6,7); 输出(m+2,接口.Echo("中 文"));'
                   '尝试{接口.Missing();}捕获(e){输出("caught");};',
                   ["15 中 文!", "caught"])

    def test_bigint(self):
        self.check("设 a=123456789012345678901234567890; 设 b=-123456789012345678901234567890;"
                   '输出(大数转字符串(a+1),大数位数(b),大数转字符串(2**100));',
                   ["123456789012345678901234567891 30 1267650600228229401496703205376"])
        self.check('设 n=123456789012345678901234567890; 输出(n+7,2**100);',
                   ["123456789012345678901234567897 1267650600228229401496703205376"])
        self.check('输出(大数从字符串("123456789012345678901"));', ["123456789012345678901"])
        self.check('导入.文件("../标准库/大数.at");\n输出(2**70);', ["1180591620717411303424"])

    def test_prefix_and_deref(self):
        self.check("开始(){设 n=2; 设 p=&n,q=&p; **q+=3; 设 a=[4,5],i=0;"
                   "设 r=++a[i++]; 设 k=--n; 输出(n,k,**q,r,i,a[0],2**3);}",
                   ["4 4 4 5 1 5 8"])
        self.check("预处理.浮点数长(0)\n输出(2.51,-9.5);", ["3 -10"])

    def test_postfix_targets(self):
        self.check("类 Test{公开: 设 n 存在; 构造(){n=4;}; 声明 update(){n++;};};"
                   "创建 Test:x(); x.update(); 设 a=[7]; 设 i=2; 设 p=&i;"
                   "设 old=a[0]++; (*p)--; 输出(x.n,old,a[0],i);", ["5 7 8 1"])

    def test_process_output(self):
        script = self.root / "回显 脚本.py"
        script.write_text("print(42)", encoding="utf8")
        self.check(f'设 id=子进程.启动输出("python \\"{script.as_posix()}\\"");'
                   '设 n=子进程.读取输出(id); 设 r=字符串.从内存(子进程.输出指针(),n);'
                   '子进程.等待输出(id,-1); 设 code=子进程.退出码输出(id);'
                   '子进程.关闭输出(id); 输出(code,整数(r));', ["0 42"])

    def test_reference_targets(self):
        self.check("类 Box{公开: 设 x 存在; 构造(){x=2;};}; 创建 Box:b();"
                   "设 p=&b.x; *p=9; 设 a=[5,4]; 设 i=0; 设 q=&a[i++];"
                   "循环(设 j=0;j<50;j++){a.添加(j);}; *q+=10;"
                   "a[i++]++; i=0; a[i++]+=1; 输出(b.x,*p,a[0],a[1],i);",
                   ["9 9 16 5 1"])
        for src in ("bad(){设 x=1; 返回 &x;}", "设 p=&(1+2);"):
            self.compile(self.source(src), ok=False)

    def test_manual_thread(self):
        self.check('设 n=0; Work(v){n=v;} 开始(){设 id=线程.创建("Work",8);'
                   '线程.等待(id); 输出(n);}', ["8"])

    def test_memory_copy(self):
        self.check('导入.文件("../标准库/手动内存.at");\n'
                   '创建 手动内存块:m(6); m.填充(0,6,10); m.写字节组(0,[1,2,3]);'
                   'm.复制自(m,0,1,3); '
                   '尝试{m.写字节组(4,[1,256]);}捕获(e){输出("range");};'
                   '输出(m.读字节组(0,6)); m.释放();', ["range", "[1, 1, 2, 3, 10, 10]"])

    def test_bulk_init(self):
        self.check('设 n=100000; 数组 a[n]={3,4,5}; 组集 b[2]=[7,8];'
                   'a[10]++; a.添加(6); 输出(a[0],a[10],a[n-1],a[n],b[1]);'
                   '数组 c[0]; c.添加(1); 输出(c[0]);'
                   '尝试{设 k=1; 数组 d[k]=[1,2];}捕获(e){输出("size");};',
                   ["3 1 0 6 8", "1", "size"])

    def test_stream(self):
        dest = (self.root / "data.txt").as_posix()
        self.check('导入.文件("../标准库/文件流.at");\n'
                   f'设 path="{dest}"; 创建 记录写入流:w(path); w.写入(["abc","def"]);'
                   'w.写入(["ghi"]); w.关闭(); 创建 记录读取流:r(path);'
                   '设 a=r.读取(2); 设 b=r.读取(2); 输出(a[1],b[0],r.已读完());'
                   '写入数据流(path,[42,"中文",真,[1,2]]); 设 vals=读取数据流(path);'
                   '输出(vals[0]+1,vals[1],vals[2],vals[3][1]);',
                   ["def ghi true", "43 中文 true 2"])

    def test_merge_scopes(self):
        a = self.source("预处理.浮点数长(2)\n预处理.有 n 7\nF(){输出(n,4.1);}", "first")
        b = self.source("预处理.有 n 8\n开始(){F(); 输出(n,4.1);}", "second")
        self.compile(f"{a},{b}")
        self.assertEqual(self.output(a), ["7 4.10", "8 4.100000"])

    def test_file_workers(self):
        a = self.source("开始(){输出(F(),G());}", "主")
        b = self.source("F(){返回 42;}", "子模块一")
        c = self.source('导入.文件("lib.at");\nG(){返回 U();}', "子模块二")
        self.source('U(){返回 "中文";}', "lib")
        result = self.compile(f"{a},{b},{c}", "-ATM<3>", "-A")
        self.assertEqual(result.stderr.decode("utf8", "replace").count("文件进程="), 2)
        self.assertEqual(self.output(a), ["42 中文"])
        self.compile(f"{a},{self.root / 'missing.at'}", ok=False)
        self.compile(f"{a};{a}", ok=False)

    def test_bundled_import(self):
        path = self.source('导入.文件("标准库/网络.at");\n输出(网络参数编码("x&y"));')
        result = subprocess.run([api.CC, "-exe", path.name], cwd=self.root,
                                capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.output(path), ["x%26y"])

    def test_nested_switch_break(self):
        self.check('设 n=0; 循环(设 i=0;i<4;i++){判断(i){'
                   '是 1: 如果(i==1) 跳出; n+=100; 跳出; '
                   '是 2: 继续; 不是: n+=2; 跳出; } n++;} 输出(n);', ["7"])
        self.compile(self.source("判断(1){是 1: 跳出; 是 1: 跳出;}"), ok=False)

    def test_branch_chain(self):
        branches = "".join(f"又如果(x=={i}) 输出({i});" for i in range(1, 201))
        self.check("开始(){设 x=199; 如果(x==0) 输出(0);" + branches +
                   "否则 输出(-1);}", ["199"])

    def test_separators(self):
        path = self.source('设 x,y; 输入(&x,&y,分隔符:"|");'
                           '输出(y,x+1,2.5,分隔符:"::"); 输出("a","b",分隔符:"");')
        self.compile(path)
        self.assertEqual(self.output(path,b"3|hello world\n"),
                         ["hello world::4::2.500000", "ab"])

    def test_millisecond_wait(self):
        path = self.source("预处理.ATM(2)\n开始(){设 t=微秒时间();"
                           "循环(设 i=0;i<20;i++){等待 0.001秒;}; 输出(微秒时间()-t);\n预处理.结束\n"
                           "设 job=异步{设 start=微秒时间(); 等待 0.025秒; 返回 微秒时间()-start;};"
                           "输出(等待 任务(job));}")
        self.compile(path)
        main, task = map(int, self.output(path))
        self.assertGreaterEqual(main, 10000)
        self.assertGreaterEqual(task, 24000)

    def test_atm_off(self):
        path = self.source("预处理.ATM(2)\n预处理.如果(0): 输出(9)\n输出(7);")
        self.compile(path)
        self.assertEqual(self.output(path), ["7"])
        self.assertNotIn(b"call atl_atm_start", subprocess.check_output([api.CC, path]))

    def test_atm_reuse(self):
        path = self.source("预处理.ATM(4)\nF(x){返回 x*x;}"
                           "开始(){设 a=F(3); 设 b=F(3); 设 c=F(5); 输出(a,b,c);}")
        result = self.compile(path, "-A")
        self.assertIn("自动任务=2 结果复用=1", result.stderr.decode("utf8", "replace"))
        self.assertEqual(self.output(path), ["9 9 25"])

    def test_atm_parameters(self):
        path = self.source("输出(3);", "ATM演示")
        for args in (("-ATM+:", "c(4", "g(20)"), ("-ATM+:", "c(2))"), ("-ATM+:",)):
            self.compile(path, *args, ok=False)
        result = subprocess.run([api.CC, "-exe", path.name, "-ATM<2>"], cwd=self.root,
                                capture_output=True, timeout=20)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(self.output(path), ["3"])

    def test_atm_vector_loop(self):
        path = self.source(Path("tests_engineering/atm_loop.at").read_text(encoding="utf8"))
        result = self.compile(path, "-A")
        self.assertIn("向量循环=2", result.stderr.decode("utf8", "replace"))
        lines = subprocess.check_output([path.with_suffix(".exe")], timeout=30).decode().splitlines()
        self.assertRegex(lines[0], r"^(GPU|CPU) 0 24573 8192$")
        self.assertEqual(lines[1], "CPU 4.500000 6.500000 2")

    def test_http(self):
        class Handler(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                self.send_response(200)
                self.end_headers()
                self.wfile.write(self.path.encode("ascii"))

            def do_POST(self):
                self.send_response(200)
                self.end_headers()
                self.wfile.write(self.rfile.read(int(self.headers["Content-Length"])))

            def log_message(self, *args):
                pass

        with http.server.HTTPServer(("127.0.0.1", 0), Handler) as server:
            worker = threading.Thread(target=server.serve_forever, daemon=True)
            worker.start()
            try:
                self.check('引用.包导入("HTTP");\n'
                           f'设 url="http://127.0.0.1:{server.server_port}/test";'
                           '输出(HTTP.网络查询(url,["q"],["a b"]));'
                           '输出(HTTP.网络提交表单(url,["x"],["a&b"]));',
                           ["/test?q=a%20b", "x=a%26b"])
            finally:
                server.shutdown()
                worker.join()


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0], *sys.argv[2:]], verbosity=2)
