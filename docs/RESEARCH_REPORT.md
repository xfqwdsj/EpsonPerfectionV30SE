# Epson Perfection V30 SE 驱动与协议研究报告

## 范围与证据优先级

本报告研究 **Epson Perfection V30 SE**（USB `04B8:0139`，ModelCode `ES008B`，Model ID `0x8B`）的官方驱动、固件、native 8B 协议和图像处理能力。结论分为三类证据：V30 SE 官方 Windows 3.5.0.1 驱动与固件、同族设备的官方实现、以及公开源码或论文。

V30 SE 的型号、固件和扫描协议以官方 Windows 3.5.0.1 包中的 `Esxuin8B.dll` 和 `Esfw8B.bin` 为首要依据。普通 V30/V300（`04B8:0131`）和 GT-F720/GT-S620 的官方实现具有同族 8B 命令族，可用于对照，但不作为 V30 SE 专属固件或校准值的替代来源。

### V30 SE 官方 Windows 3.5.0.1

官方安装包由 Epson 中国产品页和驱动器接口提供，驱动器列表 API 为 <https://www.epson.com.cn/api/Service/drive/45c0636993aa463186a4d6de2ec701fe>，安装包地址为 <https://eposs.epson.com.cn/EPSON/assets/resource/Download/Service/driver/Scanner/PerfectionV30SE/ESCAN.zip>，压缩包 SHA-256 为 `3241cf615d1b9e8aa59a7dc2c001c9d2a2facbccdbbed725f61f17ae959e439f`。`Es8b.inf` 声明设备名 `EPSON Perfection V30 SE`、`USB\VID_04B8&PID_0139`、`DriverVer` 3.5.0.1 和 `ModelCode="ES008B"`，并带目录签名 `Es8b.cat`。

`ModUsd.cab` 包含 65,793 字节固件 `Esfw8B.bin` 和 x64 PE32+ 解释器 `Esxuin8B.dll`。解释器导出 `INTInit`、`INTRead`、`INTWrite`、`INTClose`、`INTGetInterpreterError`，通过 `INTInit` 接收两个低层 USB 回调。V30 SE 官方固件 SHA-256 为 `84a0a72b820445c38b05666ebb4f536fe0ae9f0a4010de259edc1c45404eb732`。`EsCore.cab` 与普通 V30 3.5.0.4 相同，型号差异集中在固件、`ES008B.hrd`、`EsMBC.dll` 和 INF。

### 同族与公开实现参照

**Epson 官方 I-Scan 2.30.4。** 下载地址为
<https://download2.ebz.epson.net/iscan/general/rpm/x64/iscan-bundle-2.30.4.x64.rpm.tar.gz>，
SHA-256 为 `b320393f1be362bbceda509158d2a17caf17544862b5a3f08969f5f9f48b5a4b`。

**GT-F720 插件 2.30.4。** 下载地址为
<https://download2.ebz.epson.net/iscan/plugin/gt-f720/rpm/x64/iscan-gt-f720-bundle-2.30.4.x64.rpm.tar.gz>，
SHA-256 为 `40588c4d7ad0e6049091b60b3a9ce895fe11180bd3f4f02e9e20189bc5aacbf6`。其固件 SHA-256
为 `ed5af9163e1fa54596cbcbc335bd9e598e235c330affa3d2ab032a7a0aa00413`；README 列出 GT-F720、
GT-S620、Perfection V30 和 Perfection V300 Photo，数据表只登记 `04B8:0131`。

**SANE Backends 1.4.0。** `epson2.desc` 将 V30/V300/GT-F720 标为 unsupported；公开源码只提供
`0x8B` 型号与颜色矩阵线索，没有可用于 `04B8:0139` 的完整 native 驱动。

**Epson epkowa 镜像。** `hean01/iscan` 分支 `iscan-2.29.1-5` 的 tarball SHA-256 为
`bc09b6b1fb084315feb57e9c485d992e221750380cb98c2c910ff2ce5d556912`，提供 `int_init`、
`int_write`、`int_read` 与 ESC/I 命令级参考；V30 系列仍依赖非自由解释器插件。

### macOS ICA 5.8.23 的角色

Epson 中国 V30SE 页面列出 macOS ICA 5.8.23，下载地址为
<https://eposs.epson.com.cn/EPSON/assets/Master/ecc-resource/soft/scanner/ESICA_v5.8.23_41_e.dmg>，
SHA-256 为 `3dee4cd767cb069e2dbe84397f91aebd12061a2181f517a59a28efa52ed0b1e2`。包内
`EPSON Scanner.app` 的 `DeviceMatchingInfo.plist` 只匹配 `04B8:0131`，`ModelInfo.plist` 只有
`0x0131` 与 Model ID `8B`；包内没有 `04B8:0139`、`V30SE` 或 `V30 SE`。其固件哈希与 GT-F720 Linux
相同，属于同族参照。

该包仍可用于同族协议和 macOS USB/ICA 集成研究。`EPSON Scanner.app` 直接链接 IOKit 与 ICADevices，Objective-C 元数据包含 `readPipeToBuffer:bufSize:`、`writePipeWithBuffer:bufSize:`、`dealWithPipes` 和 `m_maxBulkPacketSize`；`Interpreter 8B.bundle` 则提供同族解释器参考。V30 SE 的专属型号与固件结论仍以 Windows 3.5.0.1 包为准。

## USB 与固件装载

V30 SE 固件是 65,793 字节的 EDLA 容器：0x100 字节头、65,536 字节主体和一个校验字节。主体末字节按前 65,536 字节的模 256 和重写。固件识别使用容器、长度、主体校验以及完整文件 SHA-256；非自由固件在运行时由调用方配置。

未加载固件时，初始化先查询 `1B03` 首字节的 `0x10` 位，再执行 `1B06`、长度 `0x10001`、65,536 字节主体、校验字节、`1B16` 和 `0x80` 的官方写入序列。已加载固件时，流程先查询状态，再经过 `1E93`、`01`、`1E8E`、时间令牌、`1B03`/`1E53` 与 `1B40`/`1E53` 完成初始化。`1E8E` 后六字节令牌的生成公式已与官方解释器核对：`t=time(nullptr)`，超过 `0x3c266ff` 时减去 `0x3c26700`，`v=(t % 0x7861f80)/0xe10`，输出为 `{0x0B, 0x00, LE32(v)}`。

### 会话关闭与忙状态

官方 x64 `Esxwia8b.dll` 的设备反初始化路径删除解释器包装时调用 `EIFree`；`EIFree` 释放 `Esxuin8B.dll` 触发其 `DllMain(DLL_PROCESS_DETACH)`。x86 `Esint8B.dll` 的 `DllMain` 同样调用 `INTClose`。两条路径最终进入解释器内部统一的会话关闭例程，执行相同动作：发送 `1E93`、读取应答字节、写入 `00`、再读取一个应答字节；官方忽略关闭序列的 I/O 失败并继续释放传输句柄。打开、关闭和 `INTClose` 本身没有固定 `Sleep`、重开冷却或次数限制；官方 Windows 传输层对 `ReadFile`/`WriteFile` 使用 300 秒重叠等待。忙状态由协议级轮询处理：解释器的 `1B40` 处理分支与状态准备路径每 50 ms 查询一次 `1B03`，直到 `status[0] & 0x42 == 0`；扫描状态轮询以 1 秒为间隔、最多检查 90 次。

USB 逻辑读取上限为 65,535 字节，包含 8 字节 stream overhead。macOS 实际 bulk transfer 需要匹配 512 字节包边界，传输层因此使用 65,536 字节宿主缓冲并保留跨读取余量，避免逻辑长度与包边界不一致引起的 overrun。

## 设备信息与扫描计划

### `1E53`、`1E57` 与字段继承

真机返回的 42 字节 `1E53` 信息块为：

`640000006400000000000000000000005003000092040000000100000003000000800000000000000000`

前 24 字节是六个 little-endian `uint32`：`100, 100, 0, 0, 848, 1170`。`info_block[29]=0x03`，`info_block[33]=0x80`，其余字节属于设备状态字段。

发送 `1E57` 前会重新读取 `1E53`。`1E57` 覆盖几何、DPI、颜色、格式和行块计数，并继承 `1E53` 的尾随设备字段。RGB 颜色码为 `0x13`，灰度与二值颜色码为 `0x00`；8-bit、16-bit、二进制的格式码分别为 `0x08`、`0x10`、`0x01`。

### 坐标、对齐与范围

300 DPI 的原生宽度按 384 单位 tile 向上对齐，其他 DPI 按 16 单位对齐。`1E57` 保留请求宽度，驱动按 `valid_row_bytes` 裁回目标宽度。4800 DPI 的行数先将请求高度按偶数对齐，再加 profile 的 `extra_lines`；`1E01[2]` 仍按 `ceil(height * 2400 / dpi)` 计算。

`1E41` 的范围起点为 `base(dpi) + floor(left * 100000 / rate)`，其中 `rate=min(100000, dpi*250)`；存在余数时加 4，4800 DPI 再按 4 对齐。范围终点按 `raw_units * width_num / width_den` 扩展。

`1E01` 垂直范围表存在三档分支：小范围保留 2048 字节表，`raw>=0x402` 使用 512 字节固定表并设置 `FF/FF/10` 标记。`info_block[29]=0x03` 选择三份相同的 8192 字节校准表；`info_block[33]=0x80` 写入最终 `1E41` 的 offset 16。

### cal2 分段与状态轮询

cal2 每行读取长度为 `width_span * 6`。当 `64 * cal_line_bytes` 超过 1,700,000 时，按官方整数除法拆成多个段，每段发送 `1E41`、`1B03` 和 `1E47`。分段不整除 64 时沿用官方实际行数，例如 1200 DPI、宽度 10000 为 3 段、每段 21 行，共 63 行；1200 DPI、宽度 9924 的实体设备也完成了 3×21 行路径。实体机进一步验证了 2400 DPI 宽度 17664/20352/20400 的 4/5/5 段路径，以及 4800 DPI 宽度 40704/40800 的 10 段路径，均完成校准流与图像输出。

状态轮询遵循官方解释器：`1E04` 返回 `0x02` 时继续等待到 `0x01`；`1B03` 状态字节满足 `(status[0] & 0x42) != 0` 时按 50 ms 间隔轮询。真机出现过 `1E04=0x03` 分支，官方解释器对此发送 `1E45` 和 `0x10`，驱动已按该语义实现。

扫描取消序列由官方解释器的取消路径确认：向设备发送 `1E18`，等待 1000 ms，再读取一个应答字节。该 1 秒是官方解释器中的固定落稳窗口，不是设备文档规定的参数；实测去掉它后立即读取会拿到旧图像流字节 `0x3c`，且下一次状态写入超时，因此驱动保留了这段窗口。实体机在已进入图像流后调用取消时，`cancel()` 立即返回，`1E18` 后约 1005 ms 收到应答，扫描约 1007 ms 返回 `CANCELLED`（诊断 125），随后 100 DPI 64×8 恢复扫描成功。

连续扫描不依赖固定延时。扫描结束后设备仍需机械恢复，真机 `1B03` 首字节按 `0x58` → `0x1a` → `0x18` 变化；驱动在初始化和每次扫描前按 50 ms 轮询 `1B03`，等待 `(status[0] & 0x42) == 0`，总等待受 `io_timeout` 限制，超时返回 `TIMEOUT`（诊断 130）；关闭时发送官方 `1E93 00` 会话关闭序列。实体机上同一打开句柄零延迟二次扫描与关闭后零延迟重开均在 3 轮连续测试中成功，不再依赖固定等待 1000 ms。

## 原始图像流与校准

图像流为三通道小端 RGB；16-bit 每样本 2 字节，8-bit 每样本 1 字节，行 stride 按对齐后的原生宽度计算，每个块末尾包含 8 字节 overhead。灰度权重为 `(25*R + 78*G + 25*B) >> 7`，8-bit 与 16-bit 使用相同比例。`1E57` 的颜色/数据格式参数属于采集请求并影响原生扫描计划；二值采集请求仍可发送 `data_format = 0x01` 和 600 DPI 专用时序，但解码返回的是未阈值化的 8-bit 单色采样，不在驱动内执行自适应阈值或抖动。驱动保留 cal1/cal2 shading 查找表，当前采集路径输出未校准像素，shading 校准只在后处理中应用一次；最终二值打包只由后处理的 `output_color_mode = binary` 触发。

600 DPI 原始流分析显示，G 相对 R 偏移 `-12` 行，B 相对 R 偏移 `-24` 行，与扫描计划的 `extra_lines=24` 对应。驱动按 `R_raw[y+b]`、`G_raw[y+g]`、`B_raw[y]` 对齐，其中 `g=extra_lines/2`、`b=extra_lines`。对齐后，12 个纹理区域的通道位移均为 `(0,0)`。

cal1 为 16 行白参考，cal2 为按实际分段行数读取的暗参考。逐列逐通道在 16-bit 域计算：

`(raw16 - dark) * 65535 / (white - dark)`

结果截断到 16-bit 范围。校准流每行有 `width_span` 列，而原生图像行有 `raw_units` 像素；100/200/300 DPI 的比例分别为 4×、2×、4/3×，600 DPI 及以上为 1:1。驱动按 `x * width_span / raw_units` 对白/暗参考做线性插值，使校准列与图像列对应。

## 实体设备验证

实体设备通过官方 `1B06`、`1B16`、`0x80` 序列写入 V30 SE 官方固件。设备验证使用代码检查图像尺寸、文件头、通道位移和校准流，不依赖人工查看扫描图。

已覆盖的结论如下：

| 类别 | 已验证内容 |
| --- | --- |
| 分辨率 | 100、200、300、600、1200、2400、4800 DPI 全部完成。 |
| 模式与位深 | RGB8、RGB16、灰度8、灰度16、二值模式均完成。 |
| 几何边界 | 跨 384 单元宽度、非对齐宽度、最小高度、4800 DPI 偶数高度以及 `left/top` 两类垂直范围表分支均完成。 |
| 校准分段 | 600 DPI 2×32、1200 DPI 3×21、2400 DPI 4/5/5 段以及 4800 DPI 10 段路径均完成。 |
| 整页与宽幅 | 100/200/300 DPI A4 整页、600/1200 DPI 短幅以及 2400 DPI 最大 20400、4800 DPI 最大 40800 宽度图像完成。 |
| 扫描取消 | `1E18` 清理序列、约 1005 ms 应答、约 1007 ms 扫描返回及随后恢复扫描全部完成。 |
| 连续操作 | 初始化与扫描前按 50 ms 轮询忙状态后，零延迟同句柄二次扫描和零延迟重开 3/3 轮通过；关闭发送 `1E93 00`。 |
| 传输 | 65,535 字节逻辑读取、64 KiB macOS 包对齐缓冲及跨读取余量在真实流中工作。 |
| 三线 CCD | 600 DPI 纹理区域对齐后，R/G/B 通道位移为 `(0,0)`。 |

上述结论限定于已验证的 V30 SE 固件和命令路径；没有来源或实测支撑的寄存器语义、时序组合或固件内部行为不作为硬件结论。

## 固件逆向边界

`Esfw8B.bin` 的只读检查确认了 EDLA 容器结构、`EPSON GT-F720 1.02` 与 `EPSON GT-S620 1.02` 标识、重复配置表和代码样区域。该容器没有可用的符号、标准可执行头或已确认入口；对 M16C/60 等候选架构的分析未能建立可靠函数边界或交叉引用，因此固件 CPU 架构和控制流保持未确认。

协议中保留的 `1E11`、`1E21`、`1E22`、`1E42`、`1E43` 等字段名称，来自官方 DLL 调用上下文、协议 trace 与设备响应。无法确认的字段只按 wire shape 记录，不臆造硬件寄存器名称。固件内容没有作为未命名数据透传语义的额外依据。

## 后处理能力与独立算法

V30 SE 官方 Windows 驱动把后处理分散在多个模块：`EsImFl.dll` 负责锐化、反锐化、去摩尔纹、缩放和 DDE；`EsDDC.dll` 负责除尘；`esfit.dll` 提供 ICC、gamma、曝光、亮度和色彩处理；`EpBmp.dll`、`Epjpg.dll`、`Eptif.dll`、`EpPdf.dll`、`Epmtf.dll` 等负责编码。官方包中没有 PNG、PPM 或 PGM 编码器，也没有与 Floyd–Steinberg 或 4×4 有序抖动完全同名的公开模块。

本项目的图像后处理采用独立算法和独立参数语义，覆盖校准、色彩管理、色调与色彩调整、去网纹、除尘、颗粒抑制、背光校正、自动曝光、色彩恢复、ADE、反锐化、二值化和编码等能力类别。官方模块用于能力范围和架构对照，具体实现边界见 [ARCHITECTURE.md](ARCHITECTURE.md) 与 [gpu_backend.md](gpu_backend.md)。

纸张背景归一化采用分块背景估计、亮度/色度有效性门控、邻域回填、保边块图细化、前景支持软遮罩和逐通道归一化。该方法参考了块估计平滑、颜色感知背景、保边滤波和局部前景保护等公开研究；参数与阶段细节以公共头文件和实现为准。

## 参考与归属

[Leptonica](https://github.com/DanBloomberg/leptonica) 的 `adaptmap.c` 提供分块背景估计、平滑逆背景图与逐通道归一化的工程实践。[ScanTailor Universal](https://github.com/trufanov-nok/scantailor-universal) 的 `EstimateBackground` 与 `SavGolFilter` 提供平滑纸面场参照。

[Bako 等，Removing Shadows from Images of Documents（ACCV 2016）](https://civc.ucsb.edu/graphics/Papers/ACCV2016_DocShadow/PaperData/DocumentShadowRemoval-Paper.pdf) 讨论重叠块估计后的平滑，[Zhang 等，Color-Aware Background（CVPR 2023）](https://openaccess.thecvf.com/content/CVPR2023/papers/Zhang_Document_Image_Shadow_Removal_Guided_by_Color-Aware_Background_CVPR_2023_paper.pdf) 讨论背景颜色变化处的边界处理。

[Kaleb Pederson，scan-post-processor R2 cleaning report](https://github.com/kalebpederson/scan-post-processor/blob/main/research/r2_cleaning/REPORT.md) 汇总逐通道背景归一化、墨水密度、软门控与连通分量实践。[He 等，Guided Image Filtering（TPAMI 2013）](https://people.csail.mit.edu/kaiming/publications/pami12guidedfilter.pdf) 提供保边平滑方法参考。

[Kligler 等，Document Enhancement Using CVPR 2018](https://openaccess.thecvf.com/content/cvpr_2018/papers/Kligler_Document_Enhancement_Using_CVPR_2018_paper.pdf) 说明可信背景样本的空间插值及平场校正的适用边界。
