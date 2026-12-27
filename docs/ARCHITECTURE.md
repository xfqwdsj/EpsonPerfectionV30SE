# 架构

本项目的目标是让设备协议、图像算法和错误语义独立于操作系统，同时为不同平台保留原生传输和界面实现。依赖方向由外向内：平台和命令行组合核心接口，核心只通过 `scanner::core::Transport` 访问设备，不依赖 libusb 或具体 UI 框架。

## 依赖分层

| 层 | 主要目标 | 依赖与职责 |
| --- | --- | --- |
| 图像层 | `scanner_image`、`scanner_image_gpu` | CPU 参考管线与可选加速后端；色彩、缩放、滤镜、背景归一化和编码。 |
| 核心层 | `scanner_core` | 传输抽象、V30 SE 驱动、固件策略、协议规划、图像管线接口、C ABI 与诊断。 |
| 传输层 | `scanner_transport_libusb`、`scanner_transport_usbscan`、`scanner_transport_mock` | 实现 `scanner::core::Transport`；不解释扫描协议。 |
| 组合层 | `scanner_transport_registry` | 按当前 CMake 组合安装后端、查询状态并通过稳定后端枚举创建传输。 |
| 命令层 | `scanner_cli_common`、`scanner_cli` | 平台无关命令分发、持久化与输出；按能力编译系统纸张和应用共享存储模块，通过 `PlatformServices` 接收平台能力。 |
| 平台层 | `platform/` | 操作系统权限、设备枚举、原生界面与系统服务。 |

`scanner_core` 不链接具体传输实现。libusb、Windows usbscan 与 mock 后端都依赖核心的 `Transport` 接口；registry 在构建期选择实际链接的实现。因此同一套驱动与 C ABI 可以运行在实体设备、内存 mock 或其他传输实现上。

图像目标保持同样的方向：`scanner_image` 是始终可用的参考实现；`scanner_image_gpu` 提供后端无关的缓冲与调度契约，并把加速后端作为可编译实现接入。GPU 后端的选择、回退和资源所有权详见 [gpu_backend.md](gpu_backend.md)。

## 核心与传输

`scanner::core::V30SeDevice` 负责 VID/PID 策略、固件校验、设备初始化、`1E53`/`1E57` 参数块与 native 8B 扫描计划。原始行在驱动层完成通道对齐，并利用设备提供的 cal1/cal2 参考生成逐列校准表；解码后的图像交给 `scanner_image` 或 `scanner_image_gpu` 处理。协议常量、状态掩码和无法从证据还原的 wire 字段集中在私有协议头文件中，公共接口不暴露设备寄存器布局。

传输实现只负责字节流、超时与取消。libusb 后端处理 USB 设备发现、接口认领、bulk 端点读写、短读和 macOS 的包对齐限制；usbscan 后端在 Windows 上先按 SetupAPI 设备身份筛选匹配的 still-image 接口，再通过接口路径与 `usbscan.sys` 提供的 IOCTL、`ReadFile`/`WriteFile` 访问保持原厂驱动绑定的设备，匹配候选失败时保留结构化错误，仍有成功候选时继续返回可用设备；mock 后端提供确定性的固件、协议和图像响应。三者都实现相同的 `Transport` 契约，因此驱动不区分数据来自哪类 USB 传输或测试后端。

C ABI 的图像与扫描资源遵循所有权分离原则。调用方拥有不透明句柄、输入视图和输出缓冲区；核心在调用期间借用输入，成功时只写入调用方提供的容量。错误通过 `scanner_result` 返回，包含稳定的 `scanner_status`、显式数值的诊断 ID 和类型化事实载荷；未激活的诊断成员保持清零。可分配载荷（例如 `PATH`）由结果持有并由 `scanner_result_free()` 释放。离散整数集合载荷 `ALLOWED_VALUES` 的 `values` 指针借用库内不可变、静态生命周期的 `int64_t` 数组，不由 `scanner_result` 拥有且不得释放；调用方如需长期保存，应在调用 `scanner_result_free()` 前复制内容。实现不得让 C++ 异常跨越 C 边界。公共 C ABI 头的最低 C 语言标准为 C23；C++ 消费方以 C++23 编译同一组头文件。线程、取消、可空参数和缓冲区长度的完整契约以 `scanner_core/include/scanner/scanner_c_api.h` 与 `scanner_core/include/scanner/scanner_diagnostics.h` 为准。

平台支持集合、构建包含和默认传输选择是三个独立概念。公共头依据目标平台支持集合声明传输后端枚举（固定 `uint32_t` 底层类型）与后端专用诊断/负载，保留稳定 ABI ID，并让同一平台不同构建配置看到一致的枚举与结构布局；跨后端诊断保持共享。不同目标平台可能因后端专用成员裁剪而具有不同结构布局，调用方必须使用与所链接库一致的目标平台头文件和 ABI 修订重新构建，不能混用旧二进制。

CMake 的 `SCANNER_ENABLE_*` 选择本次构建包含的实现，配置期拒绝超出平台支持集合的组合，`HAVE_*` 记录实际构建结果。registry 暴露安装、信息查询和创建接口，区分非法平台 ID 与平台支持但未编译或未注册的后端；非法传输后端 ID 使用 `ALLOWED_VALUES` 载荷报告原始数值和该平台的精确合法 ID 集合，未编译或未安装的后端则不静默改用其他设备实现。

默认真实后端由独立偏好规则决定，CLI 仅在真实后端可用时提供真实设备命令，不会降级到 mock；应用根据 registry 信息隐藏不可用后端。

## 命令行与平台边界

`scanner_cli_common` 只依赖核心和抽象平台服务。`PlatformServices` 注入可用传输后端、传输创建函数、设备枚举、系统纸张查询以及应用数据目录。`scanner_cli` 入口复用同一套参数解析、扫描流程、后处理、recipe 和纸张持久化逻辑。系统纸张查询与应用共享存储是按能力组织的可选编译模块：目标平台通过 `SCANNER_CLI_SUPPORTS_*` 表示已适配实现，`SCANNER_ENABLE_CLI_*` 选择本次是否编入，`SCANNER_HAVE_CLI_*` 记录实际结果。当前 macOS 在 `scanner_cli/system_papers/printcore.cpp` 提供 PrintCore 实现、在 `scanner_cli/app_paper_storage/macos.cpp` 解析 V30Scan 容器目录，并由 `scanner_cli/app_paper_storage/storage.cpp` 维护 `custom-papers.v30` 读写契约；对应能力编入时，这些源码、平台框架和相关子命令与纸张来源才进入构建、命令分发和帮助。其他平台可以在同一能力目录下提供适配实现。

CLI 文本输出遵循稳定的流约定：正常结果和帮助信息写入 stdout，错误与实时进度写入 stderr，真正编码后的图像仍写入文件。诊断展示在 CLI 层完成，核心只提供状态、诊断 ID 与结构化载荷。枚举和载荷定义在 C 头文件中供 C23、C++23 与 Swift 共享；Swift 使用闭合枚举进行穷举，CLI 也以编译期完整 switch 检查诊断覆盖。

`platform/` 是操作系统适配层，不承担协议或算法实现。平台应用负责应用生命周期、权限、原生界面、文件访问与操作系统接入，并通过稳定 C ABI 或共享命令层接入核心。当前 macOS 应用的组成方式、Xcode/CMake 集成以及系统权限边界，见 [platform/macos/README.md](../platform/macos/README.md)。

## 默认值与效果归属

用户可见默认值集中在核心的 `scanner_core/include/scanner/core/configuration_defaults.hpp`。C++ 结构直接引用该定义；C ABI 的 `scanner_defaults_get()` 与 `scanner_builtin_papers_get()` 返回同一静态快照，Swift 和 CLI 只负责映射。界面 reset、解码缺省、CLI recipe 缺省和帮助文本都从该来源派生，不维护第二套数值。

采集参数（DPI、扫描区域、位深、块行数及经协议和设备证据确认的采集颜色/数据格式）属于驱动；shading 校准、最终灰度/二值输出、抖动、几何和图像增强属于后处理。驱动保留 cal1/cal2 的 shading 查找表供后处理使用，但不在扫描阶段自动应用；硬件二值采集模式返回未阈值化的 8-bit 单色样本，`output_color_mode = binary` 是 `PipelineOptions` 中唯一的最终二值输出与抖动触发条件。

## 可维护边界

本仓库的规范来源按职责分开：CMake 选项与目标依赖由 `CMakeLists.txt` 和预设定义，第三方依赖由 `vcpkg.json` 定义，公开 API、所有权与线程语义由公共头文件定义，界面文案由 String Catalog 定义。面向读者的文档只说明架构、设计边界和验证结论，不复制完整枚举、全部命令行参数或逐项行为清单。
