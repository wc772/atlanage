# 第三方许可证（AUI V3）

AUI V3 的 C 运行时只链接/编译以下第三方头文件；按规格 §16.1 #30 / v1.1 §12 记录许可证与版本来源。

## stb_image

- 文件：`third_party/stb_image.h`（v2.30）
- 用途：PNG / JPEG / GIF（首帧 + 动画帧 `stbi_load_gif_from_memory`）/ BMP 解码
- 许可证：public domain / MIT（stb 作者选择）；保留原文件头注释
- 版本：仓库锁定文件，不自动更新
- SHA256：`594C2FE35D49488B4382DBFAEC8F98366DEFCA819D916AC95BECF3E75F4200B3`

## nanosvg / nanosvgrast

- 文件：`third_party/nanosvg.h`、`third_party/nanosvgrast.h`
- 用途：SVG 解析与光栅化
- 许可证：zlib license（见文件头）
- 版本：仓库锁定文件，不自动更新
- SHA256：`E34FD5D084BE106CEA972D19CE5D27FD96D17BA89F8D06BDCEEE058420C8B2B0` / `79A9C5F4DB19DEBF9F3A648A1589E96D92854F245A5CB4F3D823F263785234D8`

## Vulkan-Headers

- 目录：`third_party/vulkan/include/vulkan/`、`include/vk_video/`
- 来源：KhronosGroup/Vulkan-Headers，tag `v1.3.301`。此处仅保留 Windows x64 图形后端所需的 13 个 C 头文件；其他平台或 Vulkan C++ 绑定需另取同版本头文件。
- 用途：仅编译期类型/常量；运行时动态加载 `vulkan-1.dll`，不链接导入库
- 许可证：Apache-2.0 / MIT（见 `third_party/vulkan/LICENSES/`）
- SHA256（`vulkan_core.h`）：`2EE12EDB5976EE19AE42E06A632A1C271FDB406F1006DDAB3CABB4141FA87E93`

## Noto Sans SC（可选嵌入字体）

- 文件：`third_party/fonts/NotoSansSC-Regular.otf`（8,331,336 B）
- 来源：googlefonts/noto-cjk，`Sans/SubsetOTF/SC/NotoSansSC-Regular.otf`
- 许可证：SIL Open Font License 1.1（`third_party/fonts/OFL.txt`）
- SHA256：`FAA6C9DF652116DDE789D351359F3D7E5D2285A2B2A1F04A2D7244DF706D5EA9`
- 说明：仅在工程清单 `fonts` 显式给出时嵌入；未嵌入时使用系统字体。

## rcedit

- 文件：`工具/rcedit.exe`（v2.0.0，1,360,384 B）
- 来源：electron/rcedit，release `v2.0.0`，`rcedit-x64.exe`
- 用途：构建后写 exe 图标/版本资源（MIT）
- 许可证：`工具/LICENSE.rcedit.txt`
- SHA256：`3E7801DB1A5EDBEC91B49A24A094AAD776CB4515488EA5A4CA2289C400EADE2A`

## 系统库

Windows 的 user32/gdi32/kernel32/opengl32/d3d11/dxgi/d2d1/ole32/vulkan-1/ucrtbase/msvcrt 为平台依赖，不属于本项目分发。默认使用系统字体；可选嵌入 OFL 字体。

