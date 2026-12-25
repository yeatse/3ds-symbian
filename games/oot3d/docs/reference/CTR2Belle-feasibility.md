# 参考：CTR2Belle 3DS 游戏静态重编译技术方案

> 由用户提供的 `CTR2Belle-feasibility.docx` 自动转成纯文本，表格结构已丢失。历史资料，现状以 [development.md](../development.md) 为准。

```text

Nintendo 3DS 游戏静态重编译至 Symbian Belle
Nokia 808 / N8 · 技术可行性与开发路线
2026 年 12 月  |  会话整理版  |  暂定项目名 CTR2Belle
核心结论
针对指定 3DS 游戏，在 PC 端将 ARMv6K 游戏代码静态转换为 Symbian 可执行的 ARM32 代码，并配套精简的 CTR Runtime，是值得验证的移植路线。Nokia 808 适合作为首个目标设备；N8 可作为轻量游戏的兼容目标。
双屏显示的纹理合成本身开销较小，主要风险来自游戏实际场景的 PICA200 渲染成本、CPU 内存访问转换、系统服务兼容和可用内存。Old 3DS 游戏应优先验证；New 3DS 独占游戏需要额外评估多核吞吐、缓存和内存需求。
文档范围
01  硬件及指令集对比02  静态重编译架构与现有模拟器03  CPU、内存与系统服务适配04  PICA200 GPU 与资源优化05  双屏显示与布局06  N8 / 808 / New 3DS 游戏可行性07  开发路线、验证指标与参考项目
证据边界
本文归纳此前会话中的技术讨论，未重新执行联网核验或真机基准测试。硬件第三方参数、开源仓库当前状态及游戏支持列表需在立项时复核。文中可行性等级属于相对工程判断，主频和像素数仅用于估算资源预算。

01  硬件及指令集对比
3DS 主处理器采用 32 位 ARMv6K（ARM11 MPCore），另有 ARM946E-S（ARMv5TE）承担安全及底层系统职责。Nokia N8 与 808 同属 ARM11 / ARMv6 系列设备，具备直接复用大量 ARM、Thumb 指令的基础。
参数
Old 3DS
New 3DS
Nokia N8
Nokia 808
CPU
ARM11 MPCore
ARM11 MPCore
ARM11
ARM11
主频 / 核心
268 MHz × 2
最高 804 MHz × 4
680 MHz × 1
1.3 GHz × 1
指令集
ARMv6K
ARMv6K
ARMv6 系列
ARMv6 系列
L2 缓存
无
2 MB
待确认
待确认
RAM
128 MB
256 MB
256 MB
512 MB
GPU
PICA200
PICA200
BCM2727
BCM2763
显存（参考）
6 MB
10 MB
32 MB
128 MB
图形接口
PICA200
PICA200
GLES 2.0
GLES 2.0
屏幕
400×240 + 320×240
同左
640×360
640×360

注：New 3DS 实际频率及应用可用核心取决于运行模式、系统配置与权限。Nokia GPU 显存为会话中的第三方资料值，实际可用容量须实测。
CPU 性能的初步判断
以 Old 3DS 的单应用核心 268 MHz 作参考，N8 主频约为 2.54 倍，808 为 4.85 倍。New 3DS 单核最高 804 MHz，808 为其 1.62 倍；以两个 804 MHz 应用核心作为满载假设，808 与 N8 分别仅有约 81% 和 42% 的理论周期预算。
主频比无法直接代表真实性能；IPC、缓存、内存带宽、多线程利用率及转换开销均会改变结果。3DS ARM11 支持 VFPv2、Thumb-1，缺少 NEON；Nokia 目标 CPU 的具体指令支持应通过硬件测试确认。
应用内存预算
会话中引用 Old 3DS 标准应用预算约 64 MB、New 3DS 标准应用预算约 124 MB，部分模式更高。实际移植还需计入重编译代码、Runtime、纹理缓存及 Symbian 系统占用。

02  静态重编译架构与现有模拟器
S2Arm 提供了同架构游戏代码静态转换和图形接口替换的参考思路。CTR2Belle 可将转换工作前置到 PC，设备仅运行转换后的游戏及必要的兼容层。
PC 离线转换
Symbian 设备 Runtime
提取合法取得的 ExeFS / RomFS / CRO 模块
执行重编译后的 ARM32 代码
ARM / Thumb / VFP 分析、代码生成与链接
Guest 地址转换、SVC、IPC、线程与同步
Shader 与纹理预处理、资源打包
PICA200 → GLES 2.0、双屏合成
生成目标 ELF / E32Image / SISX 所需产物
DSP 音频、文件系统、输入、存档

两种静态转换路线
路线
特点
ARM → C → ARM32
已有 3dsrecomp 思路可参考，易验证、易调试；性能受寄存器状态与编译器优化影响。
ARM → ARM32 直接重写
保留兼容指令，改写系统调用及地址访问；理论开销更低，控制流和内存处理更复杂。

现有 iOS / Android 模拟器的实现
Citra 系列以 HLE 为主，使用 Dynarmic 将 Guest ARM 指令动态转换为 ARM64 或 x86-64，结合页表、Fastmem、基本块缓存、寄存器分配及 IR 优化。GPU 模块解析 PICA200 命令并生成宿主 Shader，系统服务由 C++ 模拟。
项目
执行与平台
Azahar / Lime3DS / Citra MMJ
Android / PC 等；通常采用 Dynarmic JIT，具体图形后端随版本变化。
Folium / emuThreeDS
iOS；解释器或 JIT，取决于版本及设备权限。
Azahar FastInterp
面向无 JIT 环境的优化解释器，适合研究 fallback；ARM32 适配需评估。

Dynarmic 现有宿主后端以 ARM64 与 x86-64 为主；直接用于 Symbian ARM32 需新增后端。建议先验证现成静态转换器，再投入 ARM-to-ARM 后端。

03  CPU、内存与系统服务适配
直接静态重编译需要处理的行为
指令 / 行为
目标处理方式
普通 ARM / Thumb
保留兼容机器指令；重定位并处理 PC 相对寻址。
VFP / 特定 ARMv6K 指令
核实宿主支持，必要时替换为兼容序列或辅助函数。
SVC、CP15、TLS
改写为 Runtime 调用，模拟 Guest 线程状态。
独占访存与内存屏障
保持原始原子性、内存顺序与同步语义。
间接分支 / 函数指针
建立 Guest PC 到 Host 代码映射及跳转分发机制。
内存访问
固定映射或分段地址转换；谨慎消除热点转换。
动态模块 / 异常路径
处理 CRO、动态控制流及必要的解释器 fallback。

Guest 地址空间
0x00100000   Game Code0x08000000   Heap（常见区域）0x14000000   Linear Heap（旧版常见映射）0x1FF80000   Config Memory0x1FF82000   TLS（常见起始区域）
以上地址为讨论中的典型示例，须按 3DS 内存模式和系统版本确认。64 位宿主可通过大范围虚拟地址保留简化映射，而 Symbian 32 位进程需处理自身地址空间限制、代码段权限和加载冲突。建议采用分段映射起步，并基于实际访问轨迹优化。
精简 CTR Runtime
模块
职责
Kernel / SVC / IPC
线程、事件、互斥、内存管理、服务调用
FS / LDR / APT
RomFS、存档、模块加载、生命周期
GSP / HID
GPU 提交、显示控制、按键与触摸
DSP
音频 HLE，必要时指令级处理，输出 PCM

可借鉴 EKA2L1 的 ARM 解码、验证和 HLE 经验；Symbian EKA2 的宿主接口仍需专门实现。

04  PICA200 GPU 与资源优化
PICA200 采用可编程顶点着色器和固定功能片元处理流水线。Symbian 的 GLES 2.0 后端可覆盖其中一部分常用特性，高级状态和精度差异需要专门验证。
PICA200 特性
GLES 2.0 适配方案
Vertex Shader
将 PICA 字节码转换为 GLSL ES 1.00 顶点着色器。
Texture Combiner / Lighting
按状态生成片元着色器；控制复杂度及精度。
ETC1 / Tiled Texture
检测驱动支持；离线重排或转换，避免无条件解压。
Geometry Shader
CPU 展开或针对游戏重写。
Framebuffer Transfer
FBO、纹理复制及格式转换；处理同步和别名。
裸眼 3D
关闭立体模式，保留单眼画面。

建议的渲染管线
Game GPU Command List    → PICA200 寄存器 / 状态解析    → Shader Translator + Texture Cache + Rasterizer    → GLES 2.0 Render Target    → 双屏 Texture Compositor → EGL Surface
面向指定游戏的优化策略
在 PC 端采集游戏真实使用的 Shader、纹理格式及 GPU 状态组合，生成专属 GLSL ES 1.00 与资源索引。Runtime 保留必要的 Shader / Texture / Framebuffer Cache，并处理未覆盖状态。
控制纹理驻留容量，优先使用目标设备支持的压缩格式或 RGB565；避免 CPU 回读 framebuffer 和重复上传。对低性能设备按需降低渲染分辨率和帧率，保持原始游戏逻辑时序。
Azahar 的现代渲染后端及着色器实现可提供参考，但移植时需要针对 BCM2727 / BCM2763 的 GLES 2.0 特性和驱动限制重写或裁剪。

05  双屏显示与布局
3DS 上屏每眼有效分辨率 400×240（5:3），裸眼 3D 面板为 800×240；下屏为 320×240（4:3）。N8 与 808 均为 640×360，可使用两个原生分辨率的渲染目标，再由 GPU 合成为单一屏幕。
显示模式
尺寸 / 像素数
3DS 单上屏
400×240 = 96,000
3DS 双屏（2D）
400×240 + 320×240 = 172,800
N8 / 808 屏幕
640×360 = 230,400
3DS 双屏（立体）
400×240 × 2 + 320×240 = 268,800

双屏布局选择（640×360，保持宽高比）

其他布局包括竖屏上下排列、单屏切换、Hybrid 混合布局。单屏上屏可等比放大至 600×360。下屏触摸需从显示矩形反向映射至 Guest 320×240 坐标。
双屏 framebuffer 与显存
RGBA8888 双屏颜色缓冲为 675 KiB；假设深度缓冲也采用 32 bit，颜色加深度约 1.32 MiB，全部双缓冲约 2.64 MiB。实际还需计入 EGL Surface、驱动对齐、纹理、缓存和其他中间目标。
双屏原生渲染像素数为宿主屏幕的 75%，但最终合成、Overdraw、场景复杂度与 Draw Call 仍产生额外成本。优先使用双 FBO、单 EGL Surface，复用纹理并避免 glReadPixels。

06  N8、808 与 New 3DS 游戏可行性
808 具备更大的 CPU、RAM 和参考显存预算，适合作为首发验证设备。N8 双屏合成本身可行，主要约束为 32 MB 参考显存、较低 CPU 主频和系统可用 RAM。New 3DS 的 GPU 架构及屏幕尺寸保持一致，但应用多线程和内存需求显著提高。
游戏 / 类型
N8
808
Picross 3D: Round 2 / Pushmo
较高
高
New Super Mario Bros. 2
中等
较高
星之卡比：三重豪华
中低
较高
塞尔达：时之笛 3D
中低
中等
Mario Kart 7
低
中等
怪物猎人 4G
很低
低
以撒的结合：重生（New 3DS）
中等
较高
Minecraft New 3DS Edition
很低
中低
异度神剑 3D / 火焰纹章无双
很低
低

上述等级为会话中的主观预估，未验证各游戏是否由现有转换器支持，也未确认真机帧率。New 3DS 独占游戏应作为后期研究目标。
建议的初始性能配置
设置
N8
808
上屏内部渲染
300×180
400×240
下屏内部渲染
160×120
320×240
纹理缓存起始预算
12 MB
64 MB
优先纹理格式
ETC1（若支持）/ RGB565
ETC1（若支持）/ RGBA8888
渲染策略
低分辨率、按需副屏更新
原生双屏、动态降级

N8 上述配置的片元像素数为 73,200，约占 3DS 原生双屏的 42.4%。降低分辨率主要缓解 Fill Rate 和片元 Shader 成本；顶点、Draw Call 与 CPU 仍需分别测量。
New 3DS 可针对单核设备裁剪工作线程、预处理资源并考虑 30 FPS 目标，但必须维持游戏的同步、物理、动画与音频时序。

07  开发路线、验证指标与参考项目
阶段
交付目标
P0
devkitARM Homebrew 转换，在 808 执行 ARM / Thumb / VFP 测试。
P1
打通内存、SVC、线程、文件系统及基本输入。
P2
完成 GLES 2.0 基础渲染、纹理、双 FBO 与音频输出。
P3
选择单款轻量游戏，跑通菜单及首个可玩场景。
P4
完善关卡、存档、音频、触控与 GPU 状态兼容。
P5
依据 profile 优化 ARM-to-ARM、Shader、纹理和资源。
P6
验证 N8 低配模式与 New 3DS 实验目标，形成 PC 转换 / SISX 工具链。

真机验证指标
CPU：纯原生代码与转换代码的耗时、Guest 内存访问开销、HLE 调用和线程调度。GPU：双屏合成、典型 Shader、纹理上传、FBO 切换、Draw Call 开销与可用显存。整机：稳定帧时间（30 FPS 为 33.3 ms；60 FPS 为 16.7 ms）、峰值内存、持续运行稳定性和功耗。
参考项目与资料入口（会话中提及，需复核）
S2Arm  ·  同架构静态转换思路https://github.com/jhaizhou-ops/S2Arm
nathsou/3dsrecomp  ·  ARM-to-C、精简运行时参考https://github.com/nathsou/3dsrecomp
fearkov/3dsrecomp  ·  静态重编译与验证思路https://github.com/fearkov/3dsrecomp
Zakuro  ·  配套运行时参考https://github.com/fearkov/zakuro
Azahar  ·  GPU、系统服务、解释器https://github.com/azahar-emu/azahar
Dynarmic  ·  解码、IR 与 JIT 后端https://github.com/azahar-emu/dynarmic
3dbrew  ·  硬件、内存布局、系统服务文档https://www.3dbrew.org/
建议先在 808 上验证合法取得的 Homebrew 和轻量商业游戏，再按实测结果决定直接 ARM 重写后端的投入及 N8 / New 3DS 的支持边界。
```
