# Project Spec: OoT3D-Symbian（Route B — 原生 ARMv6K 静态二进制重写 + HLE 加载器）

## 0. 项目目标与硬性约束（Agent Guardrails）

### 目标
将 Nintendo 3DS 游戏《塞尔达传说：时之笛 3D》（固定单一版本：建议美版 v1.0，用户本地提供合法解密后的 `code.bin`、`exheader.bin` 与 `romfs/`）通过 **Route B（ARMv6K 原生二进制静态重定位 + 指令原位打补丁 + Symbian HLE 运行时）** 移植为可在 **Nokia 808 PureView（Symbian Belle FP2）** 上原生运行的 `.sisx` 程序。

### 开发与测试环境约束
*   **无 Linux 树莓派硬件**：全部开发、重定位洗表、HLE 联调与渲染验证必须在 **本地可修改源码的 EKA2L1 模拟器（Symbian Belle FP2 / RM-807 固件环境）** 中完成。
*   **最终部署目标**：Nokia 808 PureView（越狱机），硬件规格如下：
    *   CPU：单核 ARM1176JZF-S @ 1.3 GHz（支持 ARMv6K 独占指令 `LDREXB/H/D`、`STREXB/H/D`、`CLREX` 与 VFPv2，**不支持 Thumb-2、不支持 NEON**）
    *   RAM：512 MB（Symbian EKA2 弹性内存模型 FMM，32 位用户态地址空间）
    *   GPU：Broadcom BCM2763（VideoCore IV，仅 OpenGL ES 2.0 / GLSL ES 1.00）
    *   屏幕：640×360 横屏电容屏

### 不可违背的工程铁律
1.  **严禁改变原指令区长度**：对 `code.bin` 指令区的任何补丁必须严格等长原位替换（ARM 4 字节），绝不插入或删除指令，以保证所有 PC 相对寻址与字面量池偏移 100% 有效。
2.  **零 CP15 `TPIDRURW` 内核依赖**：禁止依赖 Symbian 内核保存/恢复 `c13, c0, 2`，统一使用 **256 KB 对齐栈基址 TLS** 方案，确保 EKA2L1 与真机行为完全一致。
3.  **强制指令缓存同步**：写入重定位与汇编跳板后，进入客体代码前必须调用 `User::IMB_Range(base, base + totalSize)`。
4.  **严守 BCM2763 GLSL ES 1.00 约束**：所有生成的着色器必须通过离线严格 GLSL ES 1.00 校验，禁止使用带参宏、桌面 GL 扩展或高开销 `highp` 片元运算。
5.  **版权隔离**：仓库内严禁提交任何解密后的原版 `code.bin`、`exheader.bin` 或 `romfs` 资源，仅提交分析工具、脱敏偏移元数据与运行时源码。
6.  **Bring-up 期间禁止静默吞错**：遇到未实现的 `SVC` 号、未实现的 IPC Command Header 或未登记的寄存器/纹理格式时，必须打印完整现场日志并中止（或触发断点），禁止静默返回 `0` 掩盖故障。

---

## 1. 仓库目录规划

```text
oot3d-symbian/
├── SPEC.md                          # 本文档
├── tools/
│   ├── analyze_codebin.py           # 离线静态分析器：输出 oot3d.reloc 与 oot3d.patch
│   ├── merge_reloc_hits.py          # 将 EKA2L1 内存陷阱日志自动合并回 oot3d.reloc
│   └── validate_shaders.py          # 调用 glslangValidator 严格校验 GLSL ES 1.00 着色器
├── eka2l1-patch/
│   └── 0001-3ds-reloc-trap.patch    # 本地 EKA2L1 源码补丁：PC 过滤式旧地址段陷阱 + GDB 联动
├── runtime/
│   ├── CMakeLists.txt               # arm-none-eabi-gcc + elf2e32 + makesis 构建脚本
│   ├── src/
│   │   ├── main_symbian.cpp         # Symbian 入口、EGL 窗口初始化、异常转储处理器
│   │   ├── loader.cpp               # RChunk 分配、code.bin 加载、重定位应用、IMB_Range
│   │   ├── patch_format.h           # oot3d.reloc / oot3d.patch 二进制结构定义
│   │   ├── trampolines.S            # ARMv6 汇编跳板（SVC 多返回值桥接 + 对齐栈 TLS 桩）
│   │   ├── stack_tls.cpp            # 256 KB 对齐线程栈池与 3DS TLS 布局管理
│   │   ├── hle/
│   │   │   ├── svc_dispatch.cpp     # 3DS SVC 实现（内存/线程/同步对象/IPC 入口）
│   │   │   ├── wait_objects.cpp     # 统一 KWaitObject 与 WaitSynchronizationN 调度
│   │   │   ├── ipc_router.cpp       # 解析 TLS+0x80 IPC Command Buffer 并路由
│   │   │   ├── srv_fs.cpp           # fs:USER → Symbian RFs/RFile (E:\oot3d\romfs\)
│   │   │   ├── srv_gsp.cpp          # gsp:GPU 服务与 PICA200 命令队列消费
│   │   │   ├── srv_dsp.cpp          # dsp:DSP 软件 ADPCM 解码/混音 → CMMFDevSound
│   │   │   ├── srv_hid.cpp          # hid:USER 共享内存刷新（蓝牙手柄 + 触屏虚拟键）
│   │   │   └── srv_misc.cpp         # srv: / apt:U / cfg:u / ndm:u 最小存根
│   │   └── gpu/
│   │       ├── pica_regs.h          # PICA200 寄存器与命令解析定义
│   │       ├── pica_cmd.cpp         # GPU 命令列表解析与状态追踪
│   │       ├── vshader_trans.cpp    # PICA200 顶点着色器字节码 → GLSL ES 1.00
│   │       ├── tev_shader_gen.cpp   # 6 级 TEV 片元着色器动态生成与磁盘缓存
│   │       └── gles2_backend.cpp    # BCM2763 约束版 OpenGL ES 2.0 渲染后端与单屏布局
│   └── pkg/
│       └── oot3d_symbian.pkg        # .sisx 打包描述文件
└── local_assets/                    # (.gitignore) 用户自备解密游戏文件与生成产物
    ├── exheader.bin
    ├── code.bin
    ├── romfs/
    └── generated/
        ├── oot3d.reloc
        └── oot3d.patch
```

---

## 2. 核心架构与技术规范

### 2.1 内存布局（静态段整体平移 + 动态段原生地址）

| 3DS 虚拟地址区域 | Symbian 承接方式 | 重定位策略 |
| :--- | :--- | :--- |
| `.text` + `.rodata` + `.data` + `.bss`（`0x00100000` 起） | 合并放入**单块连续** `RChunk::CreateLocalCode()`（基址 `B_code`），末尾追加 256 KB 跳板区 | 严格保持 ExHeader 规定的段间页对齐距离，使所有 PC 相对指令无需改动。仅将镜像内指向 `[0x00100000, orig_img_end)` 的 32 位绝对指针统一加 `delta = B_code - 0x00100000` |
| 应用堆（`0x08000000`） | `RChunk::CreateLocal()` | 拦截 `svcControlMemory` 直接返回真实 Symbian 地址；仅定点修补启动代码里硬编码 `0x08000000` 的极少数常量 |
| 线性堆（`0x14000000`） | `RChunk::CreateLocal()` | 零重定位。由 `svcControlMemory(MEMOP_ALLOC_LINEAR)` 动态输出真实宿主指针 |
| 线程栈（`0x10000000` 向下） | 专用 `RChunk` 切分的 **256 KB 对齐槽位** | 零重定位。线程直接使用真实物理 `SP` |
| Config Mem (`0x1FF80000`) / Shared Page (`0x1FF81000`) | 宿主内静态分配的两个 4 KB 结构体 | 离线定位字面量池引用偏移，加载时写入宿主结构体真实地址 |
| 线程 TLS & IPC 缓冲 | 每个 256 KB 对齐栈槽的最低地址 `slot_base + 0` | 通过指令原位打补丁跳转至对齐栈 TLS 桩读取 |

### 2.2 离线元数据文件契约（`patch_format.h`）

离线脚本与 Symbian 运行时必须共享以下精确二进制格式（小端序）：

```cpp
// oot3d.reloc
struct RelocHeader {
    uint32_t magic;          // 'ORLC' (0x434C524F)
    uint32_t version;        // 1
    uint32_t orig_img_base;  // 0x00100000
    uint32_t orig_img_end;   // ExHeader 计算出的 .bss 结束地址
    uint32_t entry_count;
};

enum RelocType : uint8_t {
    REL_IMG_DELTA      = 1,  // *(uint32_t*)(base + offset) += delta
    REL_SHARED_CONFIG  = 2,  // *(uint32_t*)(base + offset) = (uint32_t)&gSharedConfigPage + addend
    REL_SHARED_PAGE    = 3,  // *(uint32_t*)(base + offset) = (uint32_t)&gSharedPage + addend
    REL_APP_HEAP_BASE  = 4,  // *(uint32_t*)(base + offset) = (uint32_t)gAppHeapBase + addend
};

struct RelocEntry {
    uint32_t img_offset;     // 相对于 0x00100000 的字节偏移
    uint32_t addend;         // 仅用于 SHARED/HEAP 类型，REL_IMG_DELTA 时为 0
    uint8_t  type;           // RelocType
    uint8_t  reserved[3];
};

// oot3d.patch
struct PatchHeader {
    uint32_t magic;          // 'OPTC' (0x4354504F)
    uint32_t version;        // 1
    uint32_t entry_count;
};

enum PatchType : uint8_t {
    PATCH_SVC_WRAPPER_B = 1, // 替换 SVC 包装函数入口为 B __trampoline_svc_XX（不破坏 LR）
    PATCH_SVC_INLINE_BL = 2, // 仅当确认 LR 已压栈时使用 BL 替换非包装内联 SVC
    PATCH_TLS_TAIL_B    = 3, // 替换 getThreadLocalStorage 包装函数入口为 B __tls_stub_r0
    PATCH_TLS_INLINE_BL = 4, // 替换单条 MRC p15,0,Rd,c13,c0,3 为 BL(cond) __tls_stub_rX
};

struct PatchEntry {
    uint32_t img_offset;     // 指令相对 0x00100000 的偏移（4 字节对齐）
    uint8_t  type;           // PatchType
    uint8_t  arg0;           // SVC 号（PATCH_SVC_*）或目标寄存器 Rd 0..12（PATCH_TLS_*）
    uint8_t  cond;           // 原指令条件码 bits[31:28]，默认 0xE (AL)
    uint8_t  reserved;
};
```

### 2.3 指令重写与汇编跳板规范（`trampolines.S`）

#### A. 3DS `SVC` 接管规则
*   **优先函数级尾调用（`PATCH_SVC_WRAPPER_B`）**：Nintendo 3DS SDK 的 SVC 包装函数（如 `svcControlMemory`、`svcSendSyncRequest`）通常不压栈 `LR`，且常在 `svc` 后将出参 `r1–r3` 写回调用者传入的指针。直接把包装函数第 1 条指令替换为无链接跳转 **`B __trampoline_svc_wrapper_XX`**，即可零破坏 `LR` 并在 C++ HLE 中直接按 AAPCS 接收原始参数。
*   **裸 `SVC` 多返回值通用跳板**：针对直接以 `r0–r3` 返回多值且无复杂出参指针的叶子包装函数（如 `svcGetSystemTick` 返回 `r0:r1` 64 位整数），使用如下跳板：

```arm
.syntax unified
.arch armv6k
.arm

// 跳板池位于 RChunk 末尾（距 .text 末尾距离远小于 ±32MB，确保 B/BL 一步可达）
.macro DEFINE_SVC_TRAMPOLINE svc_num, c_handler
.global __trampoline_svc_\svc_num
__trampoline_svc_\svc_num:
    push    {r4-r12, lr}
    sub     sp, sp, #16          // 栈上分配 SvcOut { uint32_t r0, r1, r2, r3; }
    str     r0, [sp, #0]
    str     r1, [sp, #4]
    str     r2, [sp, #8]
    str     r3, [sp, #12]
    // 调用 C++: void c_handler(uint32_t r0, uint32_t r1, uint32_t r2, uint32_t r3, SvcOut* out)
    mov     r4, sp
    push    {r4}                 // 第 5 参数压栈（注意 8 字节栈对齐补齐）
    sub     sp, sp, #4
    bl      \c_handler
    add     sp, sp, #8
    ldmia   sp!, {r0-r3}         // 恢复最多 4 个返回值寄存器
    pop     {r4-r12, pc}         // 原样返回给原始调用者
.endm
```

#### B. 256 KB 对齐栈 TLS 方案（零 CP15 依赖）
*   扫描规则：在 `.text` 指令区用掩码 `(insn & 0x0FFF0FFF) == 0x0E1D0F70` 提取全部 `MRC p15, 0, Rd, c13, c0, 3`（ARM11 Thumb-1 无法编码 `MRC`，只存在于 ARM 指令区）。
*   内联 `MRC` 替换前，离线脚本必须做控制流检查确认该处 `LR` 已压栈且处于死状态；若发现任意 `LR` 活跃点，必须输出警告交由人工或跳板特化处理。替换指令须保留原指令的 `cond` 条件码 nibble。
*   栈池管理：`stack_tls.cpp` 从专用 `RChunk` 按 `0x40000`（256 KB）对齐分配线程槽位；槽位起始 `[slot_base + 0, slot_base + 0x200)` 存放 3DS TLS（`+0x80` 为 256 字节 IPC Command Buffer），线程初始 `SP` 设为 `slot_base + 0x40000` 向下生长。主线程入口前由加载器手动切到槽位 0 的对齐栈。
*   TLS 读取桩（为 `r0` 至 `r12` 各生成一份，不破坏 `CPSR` 与其余寄存器）：

```arm
// 0x3FC00 = 0xFF << 10, 0x3FC = 0xFF << 2（均为合法 ARMv6 立即数）
// 清除 SP 低 18 位（AAPCS 下低 2 位恒为 0），直接得到 256KB 对齐的 TLS 基址
.macro DEFINE_TLS_STUB reg
.global __tls_stub_\reg
__tls_stub_\reg:
    bic     \reg, sp, #0x3FC00
    bic     \reg, \reg, #0x3FC
    bx      lr
.endm
```

### 2.4 PICA200 → BCM2763 OpenGL ES 2.0 严格规范

*   **GLSL ES 1.00 语法红线**：
    *   严禁生成带参数宏（如 `#define READ_TEX(i) ...`），BCM2763 驱动编译器会直接失败；改用显式展开代码或普通 GLSL 函数。
    *   片元着色器默认 `precision mediump float;`，仅在确有深度/纹理坐标精度问题时局部加 `highp`。
    *   严禁使用 `texelFetch`、`gl_VertexID`、整数纹理、MRT 或计算着色器。
*   **纹理与帧缓冲限制**：
    *   非 2 的幂次（NPOT）纹理强制设置 `GL_CLAMP_TO_EDGE` 且禁用 Mipmap（`GL_LINEAR` / `GL_NEAREST`）。
    *   将 PICA200 的 ETC1 / ETC1A4 / RGBA4444 / RGB565 / A8 / LA8 纹理在上传时做 CPU 解码并缓存（优先映射为 GLES 2.0 原生支持的 `GL_RGB565` / `GL_RGBA4444` / `GL_RGBA8888`，避免依赖扩展差异）。
    *   强制关闭裸眼 3D，仅渲染左眼上屏（400×240），等比居中缩放至 640×360 横屏；下屏（320×240）作为按快捷键/触控边角呼出的叠加层渲染。
*   **着色器编译与缓存**：
    *   将 6 级 TEV 状态哈希化，动态拼接精简片元着色器，并将已验证源码与哈希落盘缓存，避免游玩期卡顿。

---

## 3. EKA2L1 调试补丁规范（替代 Linux 树莓派洗表）

由于 Symbian Belle FP2 下宿主 EXE 加载在 `0x00400000` 附近，会与原 3DS 镜像范围 `[0x00100000, orig_img_end)` 重叠，必须在本地编译的 EKA2L1 中打入 PC 过滤陷阱补丁：

1.  **构建开关**：支持通过环境变量或配置文件开启（`OOT3D_TRAP_ENABLE=1`），并在运行时通过特定调试 SVC（或固定日志标记）告知 EKA2L1 当前 `g_guest_chunk_base`、`g_guest_chunk_end`、`g_orig_img_end` 与 `g_delta`。
2.  **拦截位置**：在 EKA2L1 内存总线读/写入口（洗表模式关闭 fastmem，或使用解释器/Unicorn 回调）注入过滤逻辑：
    ```cpp
    const uint32_t pc = cpu->get_pc();
    const bool in_guest = (pc >= g_guest_chunk_base && pc < g_guest_chunk_end);
    const bool hit_old_3ds = (addr >= 0x00100000 && addr < g_orig_img_end);
    if (in_guest && hit_old_3ds) {
        LOG_ERROR(CPU, "MISSED_RELOC guest_pc=0x{:08X} orig_pc=0x{:08X} lr=0x{:08X} addr=0x{:08X} is_write={}",
                  pc, pc - g_delta, cpu->get_lr(), addr, is_write);
        if (g_break_on_trap) trigger_gdb_break();
    }
    ```
3.  **基址扰动测试开关**：运行时加载器支持读取 `E:\oot3d\config.ini` 中的 `dummy_pad_mb`（如 `0`、`4`、`12`），在分配 `codeChunk` 前先分配对应大小的占位 `RChunk`，强制 `B_code` 每次落入不同虚拟地址，用于验证 100% 重定位无关。

---

## 4. 分阶段执行里程碑与验收门禁（Agent Execution Plan）

Agent 必须严格按 **M0 → M5** 顺序推进。上一阶段未通过验收门禁前，不得进入下一阶段。

### Milestone M0：交叉编译工具链与 EKA2L1 陷阱基座
*   **任务**：
    1. 配置现代 `arm-none-eabi-gcc`（编译参数强制包含 `-march=armv6 -mcpu=arm1176jzf-s -mfpu=vfp -mfloat-abi=softfp`）+ `elf2e32` + `makesis` 一键构建脚手架。
    2. 在本地 EKA2L1 源码中应用 `0001-3ds-reloc-trap.patch` 并开启 GDB Stub。
    3. 编写最小 Symbian 自检程序（`selftest.sisx`）：分配 `RChunk::CreateLocalCode`、写入一小段 ARMv6 机器码、调用 `User::IMB_Range` 并执行；随后故意从该段代码中读取 `0x00100004`。
*   **验收门禁**：
    *   `selftest.sisx` 在 EKA2L1（Belle FP2 / Nokia 808 配置）下构建并运行成功。
    *   自检代码正确返回预期计算值，且故意访问 `0x00100004` 时 EKA2L1 准确打印 `MISSED_RELOC` 并命中 GDB 断点。

### Milestone M1：离线二进制分析器（`tools/analyze_codebin.py`）
*   **任务**：
    1. 解析 `exheader.bin`，提取准确的 `.text`/`.rodata`/`.data`/`.bss` 虚拟地址、大小与页对齐布局。
    2. 基于 Capstone（可选融合 `zeldaret/oot3d` 符号表）做递归下降反汇编，划分纯指令区、字面量池区与数据段。
    3. 识别全部 `SVC` 包装函数、`MRC p15, 0, Rd, c13, c0, 3` 偏移（校验 `LR` 活跃度）、`0x1FF80000/1000` 常量与镜像内绝对指针（虚表、跳转表、字面量池地址、全局指针）。
    4. 生成 `oot3d.reloc`、`oot3d.patch` 以及可读审计报告 `analysis_report.txt`。
*   **验收门禁**：
    *   生成合法的二进制元数据文件，审计报告明确列出：总 `SVC` 数量与编号分布、总 `MRC` 数量、是否存在 `LR` 活跃的内联 `MRC`、以及各类重定位项计数。
    *   脚本自带单元测试：对生成的补丁做模拟应用后，反汇编验证目标地址全部为合法等长 ARMv6 `B`/`BL` 指令且目标落在跳板区范围内。

### Milestone M2：原生加载器 + 最小内核/FS HLE（无头跑通至首帧提交）
*   **任务**：
    1. 实现 `loader.cpp`、`trampolines.S` 与 `stack_tls.cpp`（含主线程切换至 256 KB 对齐栈）。
    2. 实现最小核心 `SVC` 集合（内存、线程、互斥量/信号量/事件/定时器、`WaitSynchronization1/N`、`ArbitrateAddress`、`SendSyncRequest`）。
    3. 实现 `srv:`、`fs:USER`（直连 `E:\oot3d\romfs\`）、`apt:U`、`cfg:u`；将 `gsp:GPU` 与 `dsp:DSP` 暂时实现为记录命令队列与模拟 VBlank/P3D 中断信号的空壳。
    4. 启动 EKA2L1 陷阱循环洗表，用 `merge_reloc_hits.py` 补全漏修指针。
*   **验收门禁**：
    *   游戏完整通过 `_start`、C++ 全局构造、RomFS 初始资产读取、多线程启动，进入稳定的 `gsp:GPU` 帧提交循环（连续提交至少 60 帧不崩溃）。
    *   在 `dummy_pad_mb` 分别设为 `0`、`4`、`12` 三种随机加载基址下复测，全程 **0 条 `MISSED_RELOC` 报警**。

### Milestone M3：BCM2763 约束版 PICA200 → GLES 2.0 后端与输入接管
*   **任务**：
    1. 实现 PICA200 命令队列解析与顶点属性/索引缓冲上传。
    2. 实现 PICA200 顶点着色器转译器与最多 6 级 TEV 片元着色器生成器（严格遵守 2.4 节 BCM2763 规则），接入 `validate_shaders.py` 自动离线验片。
    3. 实现 640×360 横屏单屏布局（400×240 主画面缩放 + 快捷键呼出下屏层）与 `hid:USER` 按键映射。
*   **验收门禁**：
    *   在 EKA2L1 中稳定渲染出标题画面并进入科奇里森林（Kokiri Forest），角色可正常移动、视角切换、打开/关闭下屏装备菜单。
    *   运行时收集到的 100% 动态生成 GLSL 着色器全部通过 `glslangValidator` 严格 GLSL ES 1.00 校验，0 语法错误、0 带参宏。

### Milestone M4：音频软解、存档持久化与全流程洗表回归
*   **任务**：
    1. 实现 `dsp:DSP` 服务，在独立 `RThread` 中完成 DSP-ADPCM 解码与混音，输出至 Symbian `CMMFDevSound`。
    2. 打通 `fs:USER` 存档读写至 `E:\oot3d\save\`。
    3. 执行深度游玩洗表回归：覆盖标题动画、科奇里森林、德库树内部、海拉鲁平原、暂停菜单、道具切换、存读档。
*   **验收门禁**：
    *   上述全场景在 3 组不同 `dummy_pad_mb` 基址下均达到 **0 `MISSED_RELOC`、0 未实现 SVC/IPC 崩溃**。
    *   背景音乐与音效正常播放无明显爆音，重启模拟器后存档可正常读取。

### Milestone M5：Nokia 808 真机诊断钩子与发布打包
*   **任务**：
    1. 集成 `User::SetExceptionHandler` 异常捕获，发生硬件异常时自动将 `r0–r15`、`CPSR`、`B_code`、`delta` 与栈顶 64 字节写入 `E:\oot3d\crash.log`。
    2. 为每次着色器编译失败写入完整源码与 `glGetShaderInfoLog` 到 `E:\oot3d\shader_err.log`。
    3. 内置轻量帧率/Draw Call/着色器编译/音频耗时统计器与着色器磁盘缓存（`E:\oot3d\shader_cache.bin`）。
    4. 生成最终可安装于越狱 Nokia 808 的 `.sisx` 安装包与部署说明 `DEPLOY.md`。
*   **验收门禁**：
    *   开启诊断模式测试，模拟一次异常与一次故意语法错误的着色器，能正确生成可读日志文件。
    *   最终 `.sisx` 在干净的 EKA2L1 环境中安装并直接从 `E:\oot3d\` 载入资源启动通过。

---

## 5. Agent 启动前需向用户确认的输入项

在开始执行 **M0** 前，Agent 应先检查本地工作区；如缺失以下任一项，应**停止并向用户一次性索要路径或配置**，不得自行编造：

1. 本地已解密的《时之笛 3D》文件目录路径（需包含 `exheader.bin`、`code.bin` 与 `romfs/`）及游戏版本区域。
2. 本地 **EKA2L1 源码目录路径** 与已配置好的 Symbian Belle FP2（Nokia 808 / RM-807）ROM/系统盘路径。
3. 本地 Symbian 交叉编译工具链路径（`arm-none-eabi-gcc`、Symbian SDK 头文件/导入库、`elf2e32`、`makesis`）。