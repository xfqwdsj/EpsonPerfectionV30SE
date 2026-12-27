# AGENTS.md

本仓库实现 **Epson Perfection V30 SE**（USB `04B8:0139`，ModelCode `ES008B`，Model ID `0x8B`）的平台无关扫描核心、传输、命令行与 macOS 平台集成。实现以稳定的 C++23/C23 公共边界连接各模块；面向读者的说明以 [README.md](README.md) 为入口。

## 规范来源

- 架构与跨模块依赖见 [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md)。
- 设备协议、固件证据与实体机结论见 [docs/RESEARCH_REPORT.md](docs/RESEARCH_REPORT.md)。
- GPU 后端契约与当前 Metal 实现见 [docs/gpu_backend.md](docs/gpu_backend.md)。
- 平台边界见 [platform/README.md](platform/README.md)，macOS 细节见 [platform/macos/README.md](platform/macos/README.md)。
- 构建目标、选项和依赖分别由 `CMakeLists.txt`、`CMakePresets.json` 与 `vcpkg.json` 定义；公共 C++/C 契约以 `scanner_core/include/` 下的头文件为准；界面文案以 String Catalog 为准。

## 项目边界

- `scanner_core/` 提供传输抽象、V30 SE 驱动、固件策略、扫描计划、图像处理接口与 C ABI。核心不依赖具体 USB 实现或平台 UI。
- `scanner_core/image/` 中的 `scanner_image` 是 CPU 参考管线，`scanner_image_gpu` 提供共享 GPU 编排和按平台编译的加速后端。CPU 结果是语义参考；GPU 后端必须保留声明的回退与错误契约。
- `scanner_transport/` 中的各后端实现 `scanner::core::Transport`。registry 根据当前构建组合安装、查询并创建后端；核心不能静默替换不可用后端。
- `scanner_cli/` 包含平台无关命令层 `scanner_cli_common`、CLI 入口 `scanner_cli` 与按能力组织的可选纸张模块（`system_papers/`、`app_paper_storage/`）。平台 URL、纸张、权限和目录通过 `PlatformServices` 注入，不进入共享命令实现；纸张扩展由独立编译选项选择。
- `platform/` 只承担操作系统集成。当前包含 macOS 原生应用 `V30Scan`；平台应用的业务规则仍应收敛到核心或共享命令层。
- `research/` 由 `.gitignore` 整体排除，用于探针、下载包、解包产物、抓包和实验日志。正式文档只保留结论、来源与可复查证据。

## 构建与验证

第三方依赖由 `vcpkg.json` 管理，不把第三方源码或下载缓存提交到仓库。首次配置时复制 `CMakeUserPresets.example.json` 为被忽略的 `CMakeUserPresets.json`，填写本机 `VCPKG_ROOT`，并继承匹配平台的隐藏预设。

```sh
cmake --preset dev-debug
cmake --build --preset dev-debug
ctest --preset dev-debug --output-on-failure
```

Release 使用 `dev-release`；预设对不同后端和 GPU 选项的取值以 `CMakePresets.json` 为准。macOS 应用通过 `platform/macos/V30Scan.xcodeproj` 的外部构建 target 调用同一套 CMake 预设，不维护重复源列表。

C/C++/Objective-C++ 改动使用仓库根目录的 `.clang-format` 格式化，并以 `cmake-build-debug/compile_commands.json` 为编译数据库运行当前 LLVM 工具链的 `run-clang-tidy`。检查范围覆盖受管翻译单元，生成源通过编译数据库过滤；头文件通过真实翻译单元和 C23 头文件测试覆盖。具体命令见 [README.md](README.md)。

验证按目标族分层：Linux 覆盖平台无关核心、通用 CLI 和无硬件测试；Windows/MinGW 覆盖可移植 C++ 层；macOS 额外验证 Xcode 应用、系统纸张接口和 Metal。实体设备验证属于独立、可选层级，只能依据实际设备和测试条件允许的操作得出的结果报告，不能把仿真或推断写成硬件结论。

## 代码与文档规则

- 使用当前仓库配置的 C++23 与 C23 标准及现代标准设施。资源所有权优先使用 `std::unique_ptr`、`std::shared_ptr` 和 `std::span`；错误使用 `std::expected`。裸指针只用于非拥有视图或 C ABI 边界。
- 公共 C++ 声明使用英文 JavaDoc 风格注释，说明参数、返回值、所有权、线程、错误与取消契约。C ABI 每个导出函数都必须在头文件中写明可空性、缓冲长度、内存所有权、释放方与线程约束；修改行为时同步更新头文件与 C ABI 回归测试。
- 标识符、API、命令和依赖名保持原文。源码注释与 docstring 使用英文；面向人的项目文档可以使用中文。
- macOS 界面文案以 `Localizable.xcstrings` 与 `InfoPlist.xcstrings` 为唯一来源，使用 Xcode 生成的 `LocalizedStringResource` 符号。不要手工维护平行键值 API，不在文案中手工插入 CJK 边界空格；同值译文是否保留按语言语义判断。
- 用户可见扫描、后处理、纸张和默认处理后端值以 `scanner_core/include/scanner/core/configuration_defaults.hpp` 为唯一来源；C ABI 通过 `scanner_defaults_get()` / `scanner_builtin_papers_get()` 暴露同一快照，Swift 与 CLI 只做类型映射，不在各层复制默认字面量。平台层 reset、解码缺省和表单初值必须引用该默认来源。
- 采集层只负责硬件采集参数与验证过的原生采集格式（DPI、ROI、位深、块行数和采集颜色/数据格式）。shading 校准、最终灰度/二值转换、抖动和所有图像增强只由后处理执行；不要把主机端图像效果重新放回扫描阶段，也不要恢复与后处理重复的二值触发字段。
- 项目文档正面描述当前行为和设计原因，不记录迭代过程、临时结论或“之前如何、后来如何”的变更史。不要把文档写成逐项行为清单；具体选项、枚举和函数语义由源码、头文件与 `--help` 提供。
- 重要文档按职责分层，不相互复制：README 是入口与构建指南，架构文档说明依赖和边界，研究报告保存证据与结论，GPU/平台文档保存对应子系统约束。使用短段落和可读的标题层级，长说明不要堆在单个列表项中。
- 文档不写入个人目录、机器环境、绝对工具路径、会话状态或只对某次构建有效的输出。稳定版本号、SHA-256、协议字节和命令名属于可复查证据时保留在对应报告。

## 设备、固件与研究

- V30 SE 的官方 Windows 3.5.0.1 `Esxuin8B.dll`/`Esfw8B.bin` 是首要权威。普通 V30/V300（`04B8:0131`）与 GT-F720/GT-S620 官方解释器只作同族 8B 协议参照，除非显式实验配置，否则不能替代目标设备。
- `Esfw8B.bin` 等非自由固件不提交、不分发；运行时由调用方配置合法文件，核心校验 EDLA 容器、长度、校验字节和 SHA-256。测试使用合成或内存夹具，不依赖外部固件。
- 设备操作只使用官方定义或仓库已验证的协议路径，不发送用途不明的数据。固件写入、物理连接变化或其他有设备风险的操作必须具有明确的操作授权。
- 研究结论必须以官方实现、可复查 trace/仿真或实体机证据为依据，并标明证据等级。无法确认的固件架构、入口或寄存器字段保持为 wire shape，不根据命名猜测扩张结论。
- 上游源码、下载包和临时探针不得覆盖生产源码；研究脚本、下载物和实验日志放在仓库外的临时位置或被忽略的 `research/`。

## 本地状态与提交

- 保留工作区中已有的无关改动。未经明确要求不 commit、push、rebase 或改写历史；不得覆盖未提交的工作。
- 明确要求提交时，先检查 `git status --short` 与 `git diff --check`。提交采用 Conventional Commits 的 scope 形式，一个提交聚焦一个关注点，修复与回归测试分开。
- 构建产物、应用归档、生成的 AppIcon PNG、下载缓存、抓包和非自由固件不进入版本控制。
