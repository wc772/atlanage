"""隔离运行纵排编辑示例：没有后端 DLL，跨进程恢复长文及空文本。"""
from pathlib import Path
import os
import subprocess
import tempfile

from 工具 import embed_font

ROOT = Path(__file__).absolute().parent
SOURCE = r'''引用.文件("../../标准库/AUI3/入口.at");
图形.无头(真);
设 稿 = 空; 设 短 = 空; 设 密 = 空; 设 表 = 空; 设 主窗=0;
图形.创建(640x360){
    主窗=获取.ID();
    稿=纵排输入框("纵排","初稿",10,10,300,330);
    短=搜索框("短句",320,290,260,"非空");
    密=密码框("密码",320,238);
    表=数据表格(["标题"],3,函数(i){ 返回值 ["条目"+i]; },320,10,300,210);
    表格编辑(表,函数(i,j,v,o){ 返回值 真; });
};
设 长文 = "第一列|%0A\n第二列😀\n";
循环(设 i=0; i<8; i++){ 长文=长文+长文; };
窗.运行(1);
打印("排版="+排版当前());
如果(稿.文本=="初稿"){
    稿.文本=长文; 短.文本=""; 密.文本="口令样本";
    编辑单元格(表,1,0); 表格编辑框(表).文本="未提交的临时输入";
    A3_保存所有控件状态();
    打印("首次保存");
}否则{
    A3_设置焦点(稿); A3_输入框放光标(稿,稿.文本.长度());
    窗.运行(1);
    设 点 = 纵排光标(稿);
    打印("完整恢复="+(稿.文本==长文 && 短.文本=="" && 密.文本=="" && 表格编辑框(表)==空));
    打印("末尾空列="+(点[0]>稿.x && 点[0]<稿.x+稿.长 && 点[1]==稿.y+稿.宽-8 && 纵排命中(稿,点[0],点[1])==稿.文本.长度()));
};
'''


def main():
    (ROOT / "temp").mkdir(exist_ok=True)
    with tempfile.TemporaryDirectory(prefix="aui-edit-", dir=ROOT / "temp") as tmp:
        work = Path(tmp)
        src = work / "state.at"
        exe = work / "state.exe"
        src.write_text(SOURCE, encoding="utf-8")
        subprocess.run([ROOT / "AT-V2.exe", "-exe", src, ROOT / "atl_aui3.obj",
                        "-out="+str(exe)], cwd=ROOT, check=True, timeout=360)
        embed_font.embed(str(exe), [(embed_font.ensure_subset(), "Noto Sans SC")])
        env = dict(os.environ, AUI3_STATE="session", PATH=os.environ["SystemRoot"]+r"\System32")
        for expected in (["首次保存"], ["完整恢复=true", "末尾空列=true"]):
            run = subprocess.run([exe], cwd=work, env=env, capture_output=True, timeout=40, check=True)
            text = (run.stdout+run.stderr).decode("utf-8", "replace")
            print(text.strip())
            assert "排版=自研" in text and all(s in text for s in expected) and "运行时错误" not in text
            saved = (work / "session.ctl").read_text(encoding="utf-8")
            assert "口令样本" not in saved and "未提交的临时输入" not in saved


if __name__ == "__main__":
    main()
