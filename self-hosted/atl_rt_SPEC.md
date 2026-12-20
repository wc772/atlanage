# Atlanage 运行时接口

`atl_rt.at` 定义 Windows x64 运行时。`__rt_defs_*` 函数承载原生符号及汇编指令。链接器按符号名解析入口。

## 调用约定

| 项目 | 约定 |
| --- | --- |
| 整数与指针 | 前四个参数使用 `RCX`、`RDX`、`R8`、`R9`，其余通过栈传递 |
| 浮点 | `atl_float` 从 `XMM0` 读取双精度值 |
| 返回值 | `RAX` 保存对象指针或整数，具体类型由接口决定 |
| 栈 | 调用前 `RSP` 按 16 字节对齐，预留 32 字节参数区 |

## 对象

对象首部记录类型标签，偏移 `8` 存放值或数据地址。`atl_int` 和 `atl_float` 创建数值对象。实例数据包含字段名、字段数组、字段数及类名。布局定义见 [atl_runtime.at](atl_runtime.at)。

## 汇编

每条指令用独立的 `汇编("…");` 表示。导出入口使用 `global`，外部依赖使用 `extern`。点号开头的标签作用于当前非局部标签；跨函数调用使用全局符号。

```at
声明 __rt_example(){
    汇编("global example_identity");
    汇编("example_identity:");
    汇编("mov rax, rcx");
    汇编("ret");
    返回值 0;
};
```

## 检查

在编译器项目根目录执行 `.\发布包\AT-V2.exe -check self-hosted/atl_rt.at`。内存管理和测试命令见 [AMM](../engineering/AMM.md)。
