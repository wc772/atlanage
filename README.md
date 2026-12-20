# Atlanage 编译器

[MIT 许可证](LICENSE) · [第三方许可](third_party/NOTICE.md)

[下载 Windows x64 版](https://github.com/wc772/atlanage/releases/latest) · [Atlanage的使用文档~](Atlanage的使用文档~.md) · [编译参数](Atlanage的使用文档~.md#编译器功能与参数) · [标准库](Atlanage的使用文档~.md#标准库)

下载 `Atlanage-Windows-x64.zip`，解压后在 `AT-V2.exe` 所在目录打开 PowerShell：

```powershell
.\AT-V2.exe -exe 示例/新语法.at
.\示例\新语法.exe
```

| 主题 | 说明 |
| --- | --- |
| 语言 | [关键字](Atlanage的使用文档~.md#基础关键字专区) · [示例](示例/) · [编译与调度](docs/编译与调度.md) |
| 窗口与外部接口 | [AUI3 示例](示例/AUI3/README.md) · [控件与绘图](docs/AUI3.md) · [DLL 指南](docs/DLL指南.md) |
| 运行时 | [内存管理](engineering/AMM.md) · [运行时接口](self-hosted/atl_rt_SPEC.md) · [第三方组件](third_party/NOTICE.md) |

## 源码与测试

| 目录 | 内容 |
| --- | --- |
| [self-hosted](self-hosted/) | [编译器入口](self-hosted/atlv1.at)、[运行时](self-hosted/atl_rt.at)和代码生成器 |
| [标准库](标准库/) | 基础库、并行计算和 AUI3 |
| [测试](测试/) | [编译器、DLL 和 AUI3 测试](测试/README.md) |
| [tests_engineering](tests_engineering/) | 构建、依赖和回归测试 |
| [engineering](engineering/) | 自举、运行时构建和验证脚本 |

将压缩包解压到项目根目录下的 `发布包` 文件夹，确认 `发布包/AT-V2.exe` 存在。在项目根目录执行：

```powershell
python tests_engineering/loop_syntax.py .\发布包\AT-V2.exe
python run_tests_native.py --cc .\发布包\AT-V2.exe 01_变量声明 31_模块导入 66_中文符号 94_引子库
```

部分开发脚本从根目录加载工具链。运行这些脚本时，在开发副本中将 `发布包` 顶层的 `.exe`、`.obj` 和 `.dll` 复制到根目录，将 `发布包/工具/rcedit.exe` 复制到 `工具/`。`atl_rt_boot.obj` 仅用于自举。

`67_引用模块`、部分包管理用例及性能脚本包含本地路径，运行前按环境调整。部分性能脚本使用 AT-V1。
