# GPU 图像处理后端

`scanner_image` 是始终可用的 CPU 参考管线；`scanner_image_gpu` 在同一库中提供与图形 API 无关的缓冲、调度和完整管线编排。加速实现包括 Apple 平台的 Metal（`scanner_core/image/gpu/metal/`）和 Windows/Linux 的 Vulkan（`scanner_core/image/gpu/vulkan/`）。公共契约以 `scanner_core/include/scanner/core/image_gpu.hpp`、`scanner_core/include/scanner/scanner_gpu_support.h` 和 `scanner_core/include/scanner/scanner_c_api.h` 为准。

## 后端选择

| 请求 | 行为 |
| --- | --- |
| `cpu` | 始终执行 `scanner_image` 的 CPU 参考管线。 |
| `metal` | 要求目标平台支持、Metal 后端已编译、运行时可创建且输入受支持；否则返回 `not_supported`。 |
| `vulkan` | 要求目标平台支持、Vulkan 后端已编译、可找到满足特性的硬件设备且输入受支持；否则返回带阶段和 `VkResult` 信息的结构化错误。 |
| `automatic` | 按目标平台的独立默认策略选择可用加速后端；加速后端不可用、输入为 `binary1` 或验证报告不支持时回退 CPU。 |

目标平台支持集合（`SCANNER_GPU_SUPPORTS_METAL`、`SCANNER_GPU_SUPPORTS_VULKAN`）、CMake 构建选择（`SCANNER_ENABLE_METAL`、`SCANNER_ENABLE_VULKAN`）、实际编译结果（`SCANNER_HAVE_METAL`、`SCANNER_HAVE_VULKAN`）和运行时可用性彼此独立。公共 C/C++ 枚举只声明目标平台支持的后端，`auto=0`、`cpu=1` 始终存在，Metal 使用 `2`、Vulkan 使用 `3`，未适配的平台 ID 保持保留而不重新编号；同一平台 Debug/Release 与构建开关变化不改变公共枚举和 ABI。当前 macOS 支持 Metal，Windows 与 Linux 支持 Vulkan；`automatic` 从当前平台已声明且已编入的候选中按顺序检查运行时可用性，选择首个可用加速后端，没有可用项时回退 CPU。当前候选顺序为 Vulkan 优先于 Metal。

选择结果通过 `ProcessingResult::backend_used` 或 C ABI 的 `out_used_backend` 返回。加速路径中的 CPU 辅助阶段仍属于实际执行的加速后端；只有整个管线回退到 CPU 时，结果才标记为 `cpu`。选项验证发生在后端调度之前，非法参数不会被自动回退掩盖。显式请求不可用或不受支持的加速后端不会静默回退。

`scanner_image_process` 固定使用 CPU 参考实现；`scanner_image_processing_backend_available` 查询编译和运行时可用性；`scanner_image_process_with_backend` 接受 `auto`、`cpu`、`metal`、`vulkan` 并返回实际使用的后端。CLI 的 `--processing` 与 recipe 中的 `processing.backend` 使用同一枚举，并在各自目标平台上只接受受支持的后端名称。

## 所有权与执行模型

GPU 后端通过 `Backend` 接口分配缓冲、上传与回读数据并执行 compute dispatch。所有 GPU 资源由 RAII 对象管理；输入图像在调用期间借用，结果在返回前下载为拥有自身像素缓冲区的 `Image`。接口不暴露常驻 GPU 图像或异步提交，调用在当前线程同步完成。

连续 dispatch 在同一个 command buffer 中批量记录，并在需要回读、覆盖仍被在途命令引用的缓冲或参数/描述符容量耗尽时等待 fence。被在途命令引用的缓冲通过共享所有权保持存活，直到提交完成。阶段之间和主机读写之间使用显式内存屏障；逐像素无邻域依赖的阶段支持同址处理。返回错误时不会交付部分处理图像，内存分配失败、参数越界、设备能力不足和同步失败均通过统一错误体系报告。

## 共享着色器与入口清单

着色器源码只有一份：`scanner_core/image/gpu/shaders/image_pipeline.slang`。入口名称、编号和枚举顺序由 `scanner_core/image/gpu/kernel_manifest.def` 单一维护，C++ 入口表、Metal 构建列表和 Vulkan 构建元数据均由该清单生成或校验。

所有 compute 入口使用 64×1×1 工作组。着色器以 `dispatch_index(tid)` 计算线性调用编号，Metal 使用一维 dispatch（`tid.y == tid.z == 0`），Vulkan 在大图超过单轴工作组数量时把线性空间分块映射到 X/Y/Z 三个 dispatch 轴；每个像素或块仍只被覆盖一次。Vulkan 后端按实际 `maxComputeWorkGroupCount`、`maxComputeWorkGroupSize` 和 `maxComputeWorkGroupInvocations` 检查每组 dispatch 计划，超出设备限制时返回 `gpuDispatchLimitsExceeded`。

## Metal 实现

Metal 后端使用进程级 `MTLDevice`、命令队列和 compute pipeline 缓存，并以共享存储模式缓冲承载输入、中间结果和输出。被延迟命令引用的缓冲保持有效，已释放缓冲按大小进入调用级缓冲池复用。macOS 构建调用 host `slangc` 生成 MSL，再通过 Xcode Metal 工具链按入口编译并链接为 metallib，最终嵌入为 C++ 字节数组。

## Vulkan 实现

Vulkan 后端使用原生 Vulkan C API、Vulkan 1.2 和 SPIR-V 1.5。构建时为清单中的全部入口生成并检查 SPIR-V 与反射 JSON：反射得到 uniform block 的实际大小、工作线程尺寸和连续的 descriptor set 0 绑定。SPIR-V 与元数据作为构建产物嵌入 C++ 源文件，运行时不需要 `slangc`、Slang 源码或外部着色器文件。

设备初始化（单次进程内惰性执行）查询实际物理设备和 compute 队列，拒绝 CPU/软件设备，并查询、启用 `shaderInt8`、`shaderInt16`、8 位及 16 位 storage buffer 访问特性。默认优先离散 GPU，其次集成/虚拟 GPU；`SCANNER_VULKAN_DEVICE` 可设置为物理设备序号或设备名称的大小写不敏感子串，以显式选择适配器。设置 `SCANNER_VULKAN_VALIDATION=1` 且运行环境提供 `VK_LAYER_KHRONOS_validation` 与 `VK_EXT_debug_utils` 时启用 Vulkan validation layer。设备可用性查询仅在找到满足所需特性的硬件适配器时报告可用。初始化阶段区分驱动、层、扩展或必需特性的不可用（`not_supported`）、内存耗尽（`out_of_memory`）与其他初始化/执行错误（`image`），结构化诊断保留失败阶段和原始 `VkResult`。

缓冲采用显式所有权并按大小缓存后端内已释放且无在途命令引用的分配以复用，支持非 coherent 映射内存：写入执行 flush，回读前执行 invalidate。每次 dispatch 的参数块复制到后端拥有的 uniform 参数 arena，按 `minUniformBufferOffsetAlignment` 对齐，并按反射 uniform block 大小零填充尾部；descriptor range 由反射得到的 uniform block 大小确定。创建 descriptor set、pipeline 和 command buffer 前检查队列、描述符及内存限制；`VkResult` 通过 `PlatformErrorPayload` 保留，诊断 ID 区分实例、设备、管线、命令和内存阶段。

## 管线阶段

| 阶段组 | GPU 路径 | CPU 辅助 |
| --- | --- | --- |
| 校准、shading、裁切、缩放、颜色矩阵 | 8/16-bit GPU kernel；shading 表在提交前展开到图像列宽 | 无 |
| 背景归一化 | 粗块估计、回填、保边细化、前景遮罩与合成 kernel | 无 |
| 自动曝光、背光校正、色彩恢复、ADE | 单次受限采样后在 CPU 依次计算统计量与通道 LUT，再合成一次 GPU 应用 | 统计与 LUT 构造 |
| 去网纹、除尘、颗粒抑制、gamma、色阶与色彩调整 | 8/16-bit GPU kernel；中值滤镜使用整数中值网络，颗粒抑制区分内部与边界 | 无 |
| USM、灰度转换、有序二值化 | 水平/垂直高斯与逐像素 kernel；常用 7/9 点核使用固定长度入口 | 无 |
| ICC 配置 | CPU 侧由 lcms2 应用后再上传 GPU | ICC 变换 |
| Floyd–Steinberg 二值化 | 在管线末端回退 CPU | 误差扩散 |

`binary1` 输入不进入加速管线。`automatic` 对此回退 CPU；显式请求当前平台的加速后端返回 `not_supported`。

## 构建开关

根目录 CMake 选项 `SCANNER_ENABLE_METAL` 控制 Metal 后端，在 macOS 默认开启；`SCANNER_ENABLE_VULKAN` 控制 Vulkan 后端，在 Windows 与 Linux 默认开启。根 CMake 统一校验目标平台支持集合，并由 `SCANNER_HAVE_METAL`、`SCANNER_HAVE_VULKAN` 向内部目标明确传播实际编译结果（始终为 `0` 或 `1`）。关闭相应选项时仍构建 `scanner_image_gpu` 的共享编排与 CPU 回退路径，但不编译后端源文件、不生成着色器产物、也不链接对应图形库；查询该后端会报告未编译且不可用，显式请求返回 `not_supported`。Vulkan 运行依赖通过 vcpkg feature `gpu-vulkan` 提供，Metal 构建使用 `gpu-shaders` 提供的 host `slangc`；需要本地 validation layer 的开发验证可叠加 `gpu-vulkan-validation` feature。平台不支持的 GPU 后端 ID 在公共枚举中不声明，外部传入时返回带 `ALLOWED_VALUES` 载荷的 `invalid_argument`。

开启 Metal 需要 CMake 找到 `slangc`、`xcrun`、Metal 和 Foundation；开启 Vulkan 需要找到 `slangc`、Vulkan loader/headers 和兼容 Vulkan 1.2 的驱动。相应构建脚本分别为 `scanner_core/image/gpu/metal/build_shader.cmake` 和 `scanner_core/image/gpu/vulkan/build_vulkan_shaders.cmake`。

## 验证基线

测试覆盖 8/16-bit RGB 与灰度、校准与 shading、背景归一化、裁切和缩放、色彩与色调、局部滤镜、USM、灰度、有序二值化、Floyd–Steinberg 回退、ICC，以及 `auto`/`cpu`/`metal`/`vulkan` 选择、非法枚举、显式失败和 C23 头文件契约。整数阶段通常逐位一致；浮点阶段按实现使用容差比较。组合滤镜在阈值边界可能因 1 LSB 舍入跨过分支而放大差异，这是数值边界行为而非后端接口差异。

Vulkan 测试额外覆盖超过 X 轴工作组上限的 A4 300 DPI 全图 dispatch（2480×3508，RGB16 输入与灰度输出），用于验证分段索引完整覆盖、边界和同步。CPU 路径是语义参考；加速后端只有在给定输入和参数下保持已声明的结果契约时才视为可用。
