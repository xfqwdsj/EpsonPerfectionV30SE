# 平台集成层

`platform/` 按操作系统组织与宿主环境相关的代码。设备协议、固件策略、图像管线与稳定 C ABI 位于 `scanner_core`，传输实现位于 `scanner_transport/`。平台层只负责把这些能力接入操作系统，不重新实现核心协议或算法。

平台层承担应用生命周期、原生界面、权限声明、USB 设备枚举、系统打印服务接口、文件选择与沙盒数据目录等操作系统集成。应用通过稳定 C ABI 访问核心，并先向传输 registry 安装和查询当前构建实际包含的后端。

当前实现位于 [platform/macos/](macos/README.md)，提供原生 SwiftUI/AppKit 应用 **V30Scan**。其目录结构、Xcode/CMake 集成、运行方式、编码本地化和沙盒权限见 macOS 文档。

平台验证按目标族进行：Linux 验证平台无关核心与无硬件测试，Windows 验证可移植 C++ 层与 usbscan 传输，macOS 额外验证 Xcode 应用、系统纸张接口与 Metal 后端。实体扫描仪验证属于独立层级，只在设备和测试条件允许时执行。

当前 macOS 设备路径使用仓库内的用户态 libusb 传输和 `scanner_core` 协议，不经过系统 Image Capture/ICA 或 DriverKit 扫描仪驱动。V30 SE 的匹配规则显式包含 `04B8:0139`；原厂 macOS ICA 包只登记 `04B8:0131`，作为同族参照使用。固件文件由用户在应用中选择，不随仓库或应用分发。
