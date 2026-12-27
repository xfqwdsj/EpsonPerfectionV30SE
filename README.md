# Epson Perfection V30 SE 扫描项目

本仓库提供面向 **Epson Perfection V30 SE**（USB `04B8:0139`，ModelCode `ES008B`，Model ID `0x8B`）的平台无关扫描核心、传输实现、命令行层与 macOS 平台集成。项目使用 C++23 与 C23，以 CMake 组织构建，并通过 vcpkg manifest 管理第三方依赖。

平台无关部分包括设备协议、固件策略、图像处理、C ABI、传输抽象和共享命令层。具体 USB 实现、运行环境与用户界面位于外围模块，核心只依赖 `scanner::core::Transport` 以及已编译的图像后端。

公共 C ABI 头的最低 C 语言标准为 C23，C++ 消费方的最低标准为 C++23。头文件使用固定底层类型枚举、`constexpr` 常量和 C23 预处理语法，因此 C 调用方必须以 C23 或更高标准编译包含这些头文件的翻译单元。

## 文档

- [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)：模块边界、依赖方向、传输组合和跨语言契约。
- [docs/RESEARCH_REPORT.md](docs/RESEARCH_REPORT.md)：V30 SE 驱动来源、协议结论、固件证据与实体机验证结果。
- [docs/gpu_backend.md](docs/gpu_backend.md)：GPU 图像处理契约、后端选择规则与 Metal/Vulkan 实现。
- [platform/README.md](platform/README.md)：平台层的职责和权限边界。
- [platform/macos/README.md](platform/macos/README.md)：V30Scan 与 Xcode/CMake 集成。

## 仓库结构

| 路径 | 职责 |
| --- | --- |
| `scanner_core/` | V30 SE 驱动、协议与扫描计划、固件校验、图像处理、C ABI 与稳定诊断。 |
| `scanner_core/image/` | 独立图像目标：`scanner_image` 为 CPU 参考实现，`scanner_image_gpu` 提供共享编排与可编译加速后端。 |
| `scanner_transport/libusb/` | 基于 libusb-1.0 的设备枚举、bulk 传输、超时、取消与只读枚举接口。 |
| `scanner_transport/usbscan/` | Windows still-image 类驱动 `usbscan.sys` 的传输后端，保留系统扫描仪驱动绑定。 |
| `scanner_transport/mock/` | 内存传输后端，用于无硬件测试和 Debug 演示。 |
| `scanner_transport/registry/` | 按构建组合安装并查询传输后端，再按稳定后端枚举创建 `Transport`。 |
| `scanner_cli/` | `scanner_cli_common` 平台无关命令层、CLI 前端 `scanner_cli`，以及按能力组织的可选纸张模块。 |
| `scanner_tests/` | 核心、C ABI、CLI、图像处理与纸张互操作的 CTest 测试。 |
| `platform/` | 操作系统相关的应用、权限、界面与系统服务；当前实现为 `platform/macos/`。 |
| `docs/` | 面向使用者和维护者的正式文档。 |

`research/` 是本地研究过程目录，由 `.gitignore` 整体排除。探针、下载包、抓包和实验日志不进入版本库，只把可复查的结论与来源写入正式报告。

## 构建与测试

依赖由 [vcpkg.json](vcpkg.json) 声明，包含 Little CMS、libpng、非 Windows 平台的 libusb、供 macOS 构建期生成 Metal 着色器使用的 host `shader-slang`，以及 Windows/Linux Vulkan 后端使用的 `vulkan` 和 host `shader-slang`；可选的 `gpu-vulkan-validation` feature 安装开发验证所需的 Vulkan validation layers。依赖版本、feature 和传递依赖均以 manifest 与 CMake 配置为准。

仓库的共享 CMake 预设采用隐藏预设与本地用户预设组合。首次使用时：

1. 将 [CMakeUserPresets.example.json](CMakeUserPresets.example.json) 复制为 `CMakeUserPresets.json`。
2. 将本地文件中的 `VCPKG_ROOT` 改为本机 vcpkg 路径，并按主机架构选择继承预设。
3. 配置、构建并运行测试。

```sh
cmake --preset dev-debug
cmake --build --preset dev-debug
ctest --preset dev-debug --output-on-failure
```

Release 使用 `dev-release`。`debug` 预设启用 `SCANNER_ENABLE_MOCK`，`release` 预设关闭它。公共头按目标平台声明项目支持的后端集合；`SCANNER_ENABLE_*` 选择本次实际包含的实现，`HAVE_*` 表示构建结果。默认真实传输后端偏好独立于平台支持集合和本次构建包含项。各预设的具体取值以 [CMakePresets.json](CMakePresets.json) 为准。

macOS 默认启用 `SCANNER_ENABLE_METAL`，需要 vcpkg 提供的 host `slangc` 和 Xcode Metal 工具链；Windows/Linux 默认启用 `SCANNER_ENABLE_VULKAN`，需要 host `slangc`、Vulkan loader/headers 与满足 Vulkan 1.2 的驱动。两种后端都可分别设为 `OFF`，得到只使用 CPU 管线的核心构建；`SCANNER_HAVE_*` 由 CMake 明确提供实际编译状态。

CLI 的系统纸张查询和应用共享存储同样按能力组合：目标平台以 `SCANNER_CLI_SUPPORTS_SYSTEM_PAPERS` / `SCANNER_CLI_SUPPORTS_APP_PAPER_STORAGE` 声明已适配实现，`SCANNER_ENABLE_CLI_SYSTEM_PAPERS` / `SCANNER_ENABLE_CLI_APP_PAPER_STORAGE` 选择是否编入，结果以 `SCANNER_HAVE_CLI_*` 表达。`scanner_cli` 始终提供扫描流程、图像处理、内置纸张与显式尺寸；启用系统纸张查询后追加系统纸张来源，启用应用共享存储后追加应用共享自定义纸张来源与 `papers add` / `papers delete`。两个选项默认关闭；macOS 当前适配这两项扩展，可按需分别或组合开启。PrintCore 所需系统 Framework 仅在系统纸张能力编入时链接。

`V30Scan` 的 Xcode 工程通过外部构建目标调用同一套 CMake 构建，不维护第二套源文件列表。构建方式与权限说明见 [platform/macos/README.md](platform/macos/README.md)。

## 命令行

`scanner_cli_common` 实现平台无关命令；`scanner_cli` 提供 CLI 前端，通过 `PlatformServices` 注入设备枚举、传输创建、系统纸张查询与应用共享数据目录。帮助与命令分发以实际编入的能力为准：默认配置只列出内置纸张，编入对应扩展后追加系统/自定义纸张来源和 `papers add` / `papers delete`。后端命令根据当前构建实际编入且可用的传输后端动态显示，未编译的后端不会出现在帮助中。真实设备命令仅在真实传输后端可用时出现，不会因真实后端缺失而回落到 mock；内存后端通过独立的 `mock-scan` 显式选择。

```sh
cmake --build --preset dev-debug

# 无硬件端到端示例
./cmake-build-debug/scanner_cli/scanner_cli mock-scan \
  --output mock.png --raw-output mock_raw.ppm

# 真实设备需要可用的传输后端；设备未加载固件时再提供合法 Esfw8B.bin
./cmake-build-debug/scanner_cli/scanner_cli scan --output scan.png
./cmake-build-debug/scanner_cli/scanner_cli scan \
  --firmware /path/to/Esfw8B.bin --output scan.png
```

`scanner_cli --help` 列出当前构建实际可用的命令和参数。扫描结果可输出处理后的 PNG、PPM、PGM，也可通过 `--raw-output` 保存未经主机阴影校准的机器原始 RGB；扫描与后处理参数可保存为 recipe，在应用和 CLI 间共享。CLI 帮助中的默认值与应用默认值来自同一核心默认值定义。

## 质量检查

仓库根目录的 `.clang-format` 与 `.clang-tidy` 是 C/C++/Objective-C++ 的格式和静态检查配置。格式化与检查均基于实际编译数据库，头文件通过真实翻译单元覆盖：

```sh
find scanner_core scanner_transport scanner_cli scanner_tests \
  -type f \( -name '*.c' -o -name '*.h' -o -name '*.hpp' -o -name '*.cpp' -o -name '*.mm' \) \
  -print0 | xargs -0 clang-format --dry-run --Werror

run-clang-tidy -p cmake-build-debug -quiet \
  -clang-tidy-binary "$(command -v clang-tidy)" \
  -source-filter '^(?!.*/(?:cmake-)?build[^/]*/).*/(?:scanner_core|scanner_transport|scanner_cli|scanner_tests)/'
```

Windows PowerShell 的 `run-clang-tidy` 会把编译数据库路径规范化为反斜杠，过滤表达式相应使用 Windows 路径分隔符：

```powershell
python "$(Get-Command run-clang-tidy).Source" -p cmake-build-debug -quiet `
  -clang-tidy-binary "$(Get-Command clang-tidy).Source" `
  -source-filter '^(?!.*\\(?:cmake-)?build[^\\]*\\).*\\(?:scanner_core|scanner_transport|scanner_cli|scanner_tests)\\'
```

## 致谢

图像后处理、纸张背景归一化与文档增强在选型和验证时参考了以下公开研究与实践：

[Leptonica](https://github.com/DanBloomberg/leptonica) 的 `adaptmap.c` 与
[ScanTailor Universal](https://github.com/trufanov-nok/scantailor-universal) 的
`EstimateBackground`/`SavGolFilter` 提供了分块纸色估计与平滑背景场的工程参照。

[Bako 等（ACCV 2016）](https://civc.ucsb.edu/graphics/Papers/ACCV2016_DocShadow/PaperData/DocumentShadowRemoval-Paper.pdf)
与 [Zhang 等（CVPR 2023）](https://openaccess.thecvf.com/content/CVPR2023/papers/Zhang_Document_Image_Shadow_Removal_Guided_by_Color-Aware_Background_CVPR_2023_paper.pdf)
讨论了文档阴影消除及背景颜色变化处的处理。

[Kaleb Pederson 的 scan-post-processor 报告](https://github.com/kalebpederson/scan-post-processor/blob/main/research/r2_cleaning/REPORT.md)
汇总了逐通道背景归一化、墨水密度、软门控与连通分量实践。

[He 等（TPAMI 2013）](https://people.csail.mit.edu/kaiming/publications/pami12guidedfilter.pdf)
与 [Kligler 等（CVPR 2018）](https://openaccess.thecvf.com/content/cvpr_2018/papers/Kligler_Document_Enhancement_Using_CVPR_2018_paper.pdf)
提供了保边滤波和空间背景估计的方法参考。

更完整的证据和对应关系见 [docs/RESEARCH_REPORT.md](docs/RESEARCH_REPORT.md)。本项目按 [LICENSE.md](LICENSE.md) 发布。
