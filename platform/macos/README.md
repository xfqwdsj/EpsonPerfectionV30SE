# V30Scan for macOS

`platform/macos/` 提供原生 macOS 应用 **V30Scan**、对应的 Xcode 工程 `V30Scan.xcodeproj`，以及平台命令行前端 `v30scan-macos-cli`。应用通过稳定 C ABI 使用根仓库构建出的扫描核心与传输库，不包含第二份协议或图像算法实现。

## 应用概览

V30Scan 使用 SwiftUI 与 AppKit 构建，主窗口由 `WorkspaceSplitController`（`NSSplitViewController`）管理侧栏、内容和检查器三列，并提供原生工具栏、系统表单、文件面板、快捷操作与辅助功能语义。界面依赖系统语义颜色、材质和 AppKit 控件；旧版 macOS 使用标准材质，新版系统使用对应的 Liquid Glass 控件。

扫描会话保留未校准 RGB 原始捕获、校准数据和当前编辑参数。预览可在原始与处理后图像间切换，并保持缩放和平移状态；导出菜单可分别输出原始图像和处理结果。检查器集中提供输出、裁切、缩放、校准、背景归一化、自动增强、色调与色彩、滤镜及二值化控制，应用级设置和用户预设负责保存常用组合。历史记录仅驻留内存，限制为最多 12 条、合计 384 MiB，应用退出后不保留。

后端来自传输 registry。Debug 构建组合包含 V30 SE 的 libusb 后端和内存 mock 后端；Release 构建只包含 libusb。未编译的后端不会出现在界面中，诊断页展示编译、安装和实际可用状态。固件文件通过标准打开面板选择，并保存 security-scoped bookmark 以维持沙盒访问。

界面文案由 `V30Scan/Resources/Localizable.xcstrings` 管理，系统显示名与版权字段由 `InfoPlist.xcstrings` 管理，支持 `zh-Hans` 与 `en`。Swift 代码使用 Xcode 从 String Catalog 生成的 `LocalizedStringResource` 符号，不在代码中维护另一套键值表。

## 平台命令行

`platform/macos/cli` 构建 `v30scan-macos-cli`。它复用 `scanner_cli_common` 的全部命令实现，并注入 libusb 传输、只读设备枚举、PrintCore 默认打印机纸张查询以及应用容器数据目录。

平台 CLI 与应用共享 `custom-papers.v30`，因此 `papers add` 和 `papers delete` 的结果会反映到应用纸张列表。命令、参数和当前构建可用子命令以 `v30scan-macos-cli --help` 为准确入口；未编译后端对应的命令不会出现。

## Xcode 与 CMake 集成

应用通过 Xcode 官方支持的外部构建 target 使用根目录 CMake 构建，不复制源码列表：

1. `ScannerCoreCMake` 是一个 `PBXLegacyTarget`，在 `V30Scan` 之前调用 `Scripts/build-core.sh "$(CONFIGURATION)" "$(ACTION)"`。
2. 脚本按配置选择 `macos-app-debug` 或 `macos-app-release` 预设。预设组合根 CMake 的核心、GPU、传输与 registry 目标，并使用 `Triplets/` 中的静态应用程序 triplet。
3. 脚本将核心、图像后端、registry、已启用的传输实现和第三方静态库合并为 `.build/core-debug/libv30scan_core_bundle.a` 或 `.build/core-release/libv30scan_core_bundle.a`。
4. `V30Scan` target 链接对应归档，并通过 `ScannerCoreBridge.h` 引入 C ABI 头文件。Metal 后端只在对应构建配置启用时进入归档。

`Scripts/make-icon.py` 使用 Python 标准库生成 AppIcon 槽位；Xcode 的 `Generate AppIcon` 构建阶段会在资源处理前自动运行它，生成的 PNG 不进入版本控制。

首次构建前需按根目录 [README.md](../../README.md) 准备本地 `CMakeUserPresets.json`，并在本机预设中继承匹配架构的 `macos-arm64-app` 或 `macos-x64-app` 配置。

Xcode 中打开 `platform/macos/V30Scan.xcodeproj`，选择 scheme `V30Scan` 和 Debug/Release 后运行。工程使用 ad-hoc 签名，无需开发团队即可本机构建。命令行构建方式如下：

```sh
xcodebuild \
  -project platform/macos/V30Scan.xcodeproj \
  -scheme V30Scan \
  -configuration Debug \
  -derivedDataPath platform/macos/.build/DerivedData \
  -sdk macosx \
  build
```

Release 使用 `-configuration Release` 和独立的 derived data 目录。工程和 CMake app 预设都启用 `ONLY_ACTIVE_ARCH`，默认只为当前机器架构构建；它不是 universal binary。

## 权限、数据与边界

应用启用 App Sandbox，声明 USB 设备访问和用户选择文件读写权限。`Esfw8B.bin` 属于非自由固件，不随仓库或应用分发；用户可通过文件面板选择合法固件文件，应用在打开设备时完成容器、长度、校验字节和 SHA-256 检查。

应用设置保存为 Application Support 中的 `settings.json`，用户预设保存为 `presets.json`，自定义纸张与应用 CLI 共享 `custom-papers.v30`。Application Support 路径位于应用沙盒容器内，平台 CLI 会使用相同容器路径。

当前设备访问通过应用内静态链接的用户态 libusb 传输完成。系统 Image Capture/ICA 或 DriverKit 扫描仪驱动不在当前设备路径中；设备枚举只读取描述符，`scanner_core` 负责全部已知协议命令。libusb 与核心协议之间的契约见 [docs/ARCHITECTURE.md](../../docs/ARCHITECTURE.md) 和 [docs/RESEARCH_REPORT.md](../../docs/RESEARCH_REPORT.md)。

macOS 部署目标为 14.0，Swift 语言模式为 6.0。除 `V30Scan` 与 `v30scan-macos-cli` 外，其他操作系统集成应在 `platform/` 下作为同级实现加入，而不是把平台条件写入核心协议或图像代码。
