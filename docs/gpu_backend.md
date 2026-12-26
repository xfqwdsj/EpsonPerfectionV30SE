# GPU 图像处理后端

`scanner_image` 是始终可用的 CPU 参考管线；`scanner_image_gpu` 在同一核心库中提供与图形 API 无关的缓冲、调度和完整管线编排。当前加速实现是 macOS Metal，位于 `scanner_core/image/gpu/metal/`。公共契约以 `scanner_core/include/scanner/core/image_gpu.hpp` 和 `scanner_core/include/scanner/scanner_c_api.h` 为准。

## 后端选择

| 请求 | 行为 |
| --- | --- |
| `cpu` | 始终执行 `scanner_image` 的 CPU 参考管线。 |
| `metal` | 要求 Metal 后端已编译、运行时可创建且输入受支持；否则返回 `not_supported`。 |
| `automatic` | 优先选择当前可用的加速后端；后端不可用、输入为 `binary1` 或验证报告不支持时回退 CPU。 |

选择结果通过 `ProcessingResult::backend_used` 或 C ABI 的 `out_used_backend` 返回。加速路径中的 CPU 辅助阶段仍属于该加速后端；只有整个管线回退到 CPU 时，结果才标记为 `cpu`。选项验证发生在后端调度之前，非法参数不会被自动回退掩盖。

`scanner_image_process` 固定使用 CPU 参考实现；`scanner_image_processing_backend_available` 查询编译和运行时可用性；`scanner_image_process_with_backend` 接受 `auto`、`cpu`、`metal` 并返回实际使用的后端。CLI 的 `--processing` 与 recipe 中的 `processing.backend` 使用同一枚举。

## 所有权与执行模型

GPU 后端通过 `Backend` 接口分配缓冲、上传与回读数据并执行 compute dispatch。所有 GPU 资源由 RAII 对象管理；输入图像在调用期间借用，结果在返回前下载为拥有自身像素缓冲区的 `Image`。接口不暴露常驻 GPU 图像或异步提交，调用在当前线程同步完成。

返回错误时不会交付部分处理图像。内存分配失败、尺寸不匹配、参数越界和后端资源限制通过同一错误体系报告。公共头文件定义了完整的借用、释放、线程和取消语义，平台与上层语言只依赖该契约。

## 当前 Metal 实现

Metal 后端使用进程级 `MTLDevice`、命令队列和 compute pipeline 缓存，并以共享存储模式缓冲承载输入、中间结果和输出。连续 dispatch 在同一 command buffer 中批量编码；只有主机需要读取结果、写入仍被命令引用的缓冲或没有可复用中间缓冲时才等待完成。被延迟命令引用的缓冲保持有效，已释放缓冲按大小进入调用级缓冲池复用。没有邻域依赖的点处理阶段可同址执行；连续 gamma/色阶与自适应增强阶段先在主机侧合成 LUT，再提交一次整图处理。

着色器源码只有一份：`scanner_core/image/gpu/shaders/image_pipeline.slang`。macOS 构建在配置阶段调用 host `slangc` 生成 MSL，再通过 Xcode Metal 工具链按入口编译并链接为 metallib，最终嵌入为 C++ 字节数组。Slang 仅在构建期使用，运行时不需要源码或外部着色器文件。

| 阶段组 | Metal 路径 | CPU 辅助 |
| --- | --- | --- |
| 校准、shading、裁切、缩放、颜色矩阵 | 8/16-bit GPU kernel；shading 表在提交前展开到图像列宽 | 无 |
| 背景归一化 | 粗块估计、回填、保边细化、前景遮罩与合成 kernel | 无 |
| 自动曝光、背光校正、色彩恢复、ADE | 单次受限采样后在 CPU 依次计算统计量与通道 LUT，再合成一次 GPU 应用 | 统计与 LUT 构造 |
| 去网纹、除尘、颗粒抑制、gamma、色阶与色彩调整 | 8/16-bit GPU kernel；中值滤镜使用整数中值网络，颗粒抑制区分内部与边界 | 无 |
| USM、灰度转换、有序二值化 | 水平/垂直高斯与逐像素 kernel；常用 7/9 点核使用固定长度入口 | 无 |
| ICC 配置 | CPU 侧由 lcms2 应用后再上传 GPU | ICC 变换 |
| Floyd–Steinberg 二值化 | 在管线末端回退 CPU | 误差扩散 |

`binary1` 输入不进入 Metal 管线。`automatic` 对此回退 CPU；显式请求 `metal` 返回 `not_supported`。

## 构建开关

根目录 CMake 选项 `SCANNER_GPU_METAL` 控制 Metal 后端，在 Apple 平台默认开启。关闭时仍构建 `scanner_image_gpu` 的接口与 CPU 回退编排，但不编译 Metal 源文件、不生成 metallib，也不链接 Metal 与 Foundation；此时查询 Metal 会报告未编译且不可用。

开启后端需要 CMake 找到 `slangc`、`xcrun`、Metal 和 Foundation。构建脚本为 `scanner_core/image/gpu/metal/build_shader.cmake`，metallib 嵌入由 `embed_metallib.cmake` 完成。

## 验证基线

测试覆盖 8/16-bit RGB 与灰度、校准与 shading、背景归一化、裁切和缩放、色彩与色调、局部滤镜、USM、灰度、有序二值化、Floyd–Steinberg 回退、ICC，以及 `auto`/`cpu`/`metal` 选择和错误路径。整数阶段通常逐位一致；浮点阶段按实现使用容差比较。组合滤镜在阈值边界可能因 1 LSB 舍入跨过分支而放大差异，这是数值边界行为而非后端接口差异。

CPU 路径是语义参考。加速后端只有在给定输入和参数下保持已声明的结果契约时才视为可用；性能数据不构成跨机器保证。
