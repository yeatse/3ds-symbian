# 进度

## 里程碑

| 阶段 | 状态 | 门禁证据 |
| --- | --- | --- |
| 环境搭建 | 完成 | 见下方日志 2026-12-11 |
| M0 工具链与 EKA2L1 陷阱基座 | 完成 | 见下方日志 2026-12-11 M0、M0 GDB |
| M1 离线分析器 | 完成 | 见下方日志 2026-12-11 M1 |
| M2 加载器 + 最小 HLE，跑到首帧提交 | 完成 | 见下方日志 2026-12-11 M2 门禁 |
| M3 PICA200 → GLES2 与输入 | 门禁通过 | 见 2026-12-12 M3 触屏与着色器验收，扩展模式另记 |
| M4 音频、存档、全流程回归 | 待真机听验 | D24 三基址通过，D25–D27 验收包另测安装、音量和私有存档 |
| M5 真机诊断与发布打包 | 未开始 | — |

## M0 任务拆解

SPEC M0 按 D2、D6 修订后的内容：

1. [x] 工具链：`symbian app build` 能构建 `runtime/`（D2）。
2. [x] 陷阱补丁：在 `/root/EKA2L1` 实现 `OOT3D_TRAP_ENABLE` 开关，要点见 `docs/risks.md`
   R1 和 R3、`eka2l1-patch/README.md`。导出补丁文件，重编 EKA2L1。
3. [x] 用户告诉模拟器陷阱参数的方式：SPEC 允许用调试 SVC 或固定日志标记二选一。
   用日志标记就不必改 Symbian exec 表，实现更简单。
4. [x] GDB：确认 EKA2L1 Qt 前端打开 `enable-gdb-stub` 后，`gdb-multiarch` 能连上并在陷阱处停下（D6）。
5. [x] 自检程序 `selftest`（作为 runtime 的另一个 target，或者单独的 SDK 项目）：
   - `RChunk::CreateLocalCode` 分配内存，写入 ARMv6 机器码，调用 `User::IMB_Range` 后执行，
     检查返回值；
   - 同一个 chunk 里写入数据再执行代码（R7）；
   - LDREX/STREX 及其 B/H/D 变体、CLREX（R8）；
   - 在两个线程里分别切到 256KB 对齐的槽位栈，用 TLS 桩算出各自的 TLS 基址（R4）；
   - 故意读一次 `0x00100004`：陷阱打开时日志里出现 `MISSED_RELOC`，并命中 GDB 断点。
6. [x] 门禁：在 dynarmic 和 dyncom 两个后端各跑一遍自检程序。证据写到下方日志里。

## M2 任务拆解

1. [x] `loader.cpp`、`trampolines.S`、`stack_tls.cpp`：镜像和跳板区放进一个 `CreateLocalCode`
   chunk，主线程切到 256KB 对齐的槽位栈。
2. [x] 核心 SVC：内存、线程、mutex/semaphore/event/timer、`WaitSynchronization1/N`、
   `ArbitrateAddress`、`SendSyncRequest`。已实现启动用到的部分，其余遇到再补，未实现的一律报错退出。
3. [x] 服务：`srv:`、`fs:USER`（SelfNCCH RomFS + SaveData）、`APT:U`、`ndm:u`、`gsp::Gpu`、`cfg:u`、
   `hid:USER`、`dsp::DSP`。
4. [x] 陷阱循环：`dummy_pad_mb` 取 0、4、12 各跑一遍，`MISSED_RELOC` 为 0。
5. [x] 门禁：稳定的 `gsp::Gpu` 帧提交循环（≥60 帧）。

## M3 任务拆解

1. [x] GSP 命令进 GPU 线程按序执行：DMA、MemoryFill、DisplayTransfer、TextureCopy、命令列表，完成中断从 GPU 线程发出。
2. [x] PICA 命令列表解析：寄存器写、uniform/着色器代码/swizzle/固定属性上传、CMDBUF_JUMP、
   顶点属性和索引缓冲（客户端数组，直接读客体内存）。
3. [x] 顶点着色器转译（bool/int uniform 进程序键，LOOP/CALL 展开）和 6 级 TEV 片元着色器生成；
   渲染目标用 FBO，DisplayTransfer 出渲染目标时直接引用 FBO 纹理。
4. [x] 640×360 横屏布局：窗口为竖屏时把画面转 90° 铺满（D14）；左软键切换下屏浮层，浮层上的触摸映射到下屏坐标。
5. [x] `hid:USER` 按键、摇杆和触摸采样（D14 的默认键位）。
6. [x] 软键盘小程序 HLE，新建存档时直接返回默认名字（D14）。
7. [x] 门禁：进入科奇里森林，移动、视角、下屏装备菜单（2026-12-12 走出树屋，L 键回正视角，触摸“装备”打开装备栏）。
8. [x] 门禁：按启动日志逐个核对程序键及两阶段源码，全部通过严格 GLSL ES 1.00 校验，见下方记录。
9. [ ] 扩展模式已接入光照 LUT、立方体贴图、固定输入几何着色器和单遍气体雾。完整 mode 7 反馈、可变输入和细分几何仍待验证和实现，见 D23。
10. [x] 月亮和娜薇的光晕显出方框：EKA2L1 GLES 不接受 `GL_MIRRORED_REPEAT`，补丁 0005。

## 日志

### 2026-12-11 环境搭建

- 解包 CIA，得到 code.bin、exheader.bin 和 romfs（1771 个文件），哈希和布局记录在 `title-aqew.md`。
- 安装 `glslang-tools` 16.2、`gdb-multiarch` 17.1，以及 Python 虚拟环境 `/root/.venvs/oot3d`
  （capstone 5.0.7、pyctr 0.7.6、pytest）。
- 用 `symbian init` 生成 `runtime/`，构建成功，并通过 `symbian app run` 装进 EKA2L1 启动成功，
  证据在 `runtime/.symbian/runs/` 里。
- 工具测试 `pytest tests` 全部通过。

### 2026-12-11 远端与迁移

- 建立 GitHub 私有仓库 `yeatse/oot3d-symbian`，evoxt 用自己的 deploy key 推送（D7）。
- 新增 `scripts/bootstrap.sh`（整机准备，可重复执行）和 `scripts/migrate.sh`（在 Mac 上编排迁移）。
  bootstrap 已在 evoxt 上实跑通过，migrate 做过 dry-run，目标端 deploy key 那一段也实跑过。
  完整迁移到另一台服务器还没实际做过。

### 2026-12-11 M0

- 陷阱补丁 `eka2l1-patch/0001-3ds-reloc-trap.patch` 已应用到 `/root/EKA2L1`（基于 `157e0afdc`）并重编。
  行为与日志格式见 `eka2l1-patch/README.md`。
- 自检程序在 `selftest/`，用 `scripts/selftest.sh [--expect-trap]` 运行。机器码写进
  `RChunk::CreateLocalCode` 分配的 chunk 执行。
  808 上 CreateLocalCode 给的 chunk 在 `0x05A06000`，远离原始镜像范围。
- 门禁结果（`selftest/.symbian/runs/` 下的运行目录在本机，不进仓库）：

  | 后端 | 陷阱 | 结果 |
  | --- | --- | --- |
  | dynarmic | 开 | 11/11 通过；`MISSED_RELOC guest_pc=0x05A06110 orig_pc=0x00100110 addr=0x00100004 is_write=0` |
  | dyncom | 开 | 11/11 通过；同上，另有 `MISSED_TLS guest_pc=0x05A06100 orig_pc=0x00100100` |
  | dyncom | 关 | 11/11 通过，没有任何陷阱输出 |
  | dynarmic | 关 | 11/11 通过，没有任何陷阱输出 |

  dynarmic 报出的 PC 在这个用例里也是精确的，但 MISSED_TLS 只有 dyncom 有钩子。
- 自检发现 dyncom 的 `STREXD` 只写入低 32 位（传了 `RM` 而不是拼好的 64 位值），高字被清零。
  属于通用模拟器缺陷，已由上游 PR EKA2L1#1101（带 difftest 用例）修复并合入，原诊断补丁 0002 已删除。
- 另外两处 EKA2L1 与真机不一致，暂不处理，自检绕开了它们：
  - 访问错误杀线程用的是 `terminate`（`ExitType()==1`），真机是 `KERN-EXEC 3` panic。退出原因 3 本身正确，
    可以从 logon 的完成码拿到。
  - 808 上 `RThread::ExitReason()` 返回 `0x004C0047` 这样的垃圾值，怀疑是 Belle FP2 exec 重编号没覆盖到。
- GDB 受阻：打开 `enable-gdb-stub` 后前端启动时就阻塞等待连接，此时还没有客体线程。
  gdb 连上后发 `m0,4`，gdbstub 的 `read_memory` 解引用空的 `current_thread`，模拟器 SIGSEGV，gdb-multiarch
  随后 abort。`read_memory` 还会把 `< 0x400000` 的地址改写成进程数据段地址，和 3DS 原始地址范围冲突。
  要继续 D6 需要先修 gdbstub。注意 gdbstub 监听 `0.0.0.0:24689`，只在调试时短暂打开。
- 服务器升级到 2 核，新增 2GB swap（`/swapfile`，已写进 fstab），`ninja -j2` 不再触发 OOM。

### 2026-12-11 M0 GDB

- `eka2l1-patch/0003-gdbstub-null-thread.patch`：gdbstub 在还没有客体线程时（启动阶段就要等 gdb 连接）
  读写内存、写寄存器、删断点都会解引用空的 `current_thread`，改为回退到当前进程，没有进程时回 `E01`。
  另外在 `OOT3D_TRAP_ENABLE=1` 时只监听 `127.0.0.1`，并且不再把 `< 0x400000` 的地址改写成数据段地址。
- `0001` 补充：命中陷阱交给 GDB 后，出错的那条指令仍会执行完，随后的 reschedule 会把执行后的寄存器
  存回线程上下文。现在在交给 GDB 时保存出错时的上下文，reschedule 前装回 CPU。
- 验证（dyncom，`OOT3D_TRAP_BREAK=1`）：gdb 先连上并 `continue`，再跑自检。

  ```text
  Thread 2 "stale_read" received signal SIGTRAP, Trace/breakpoint trap.
  STOP pc=0x05a06110 lr=0x81edcaa9 r0=0x00100004
  => 0x5a06110:  ldr r0, [r0]
  ```

  PC 是出错指令，`r0` 还是执行前的值。这个模式下模拟器停在 GDB 里，自检自然不会跑完。
- 这个 gdbstub 不支持 `detach`，结束调试时直接退出 gdb，再用 `eka2l1_restart.sh` 重启前端。
- 收尾后重新跑了一遍 `scripts/selftest.sh --expect-trap`（dyncom），11/11 通过。

### 2026-12-11 M1

- 分析器：`tools/analyze_codebin.py`，实现在 `tools/codebin/`（解码、递归下降、LR 活跃度、
  补丁与重定位判定、报告、补丁模拟）。用法：

  ```sh
  tools/analyze_codebin.py --game local_assets/game --output local_assets/generated
  ```

  产物 `oot3d.reloc`、`oot3d.patch`、`analysis_report.txt`、`pointers.tsv`（每个镜像内取值的
  来源、置信度和是否重定位，供 M2 对照 `MISSED_RELOC`）都在 `local_assets/generated/`，不进仓库。
  单线程约 50 秒。还有补丁没法安排的站点时退出码为 1。
- 报告摘要（数字也记进了 `title-aqew.md`）：
  - `.text`：ARM 代码 92.96%，字面量/数据 6.62%，未解码 0.42%（16,784 字节），没有 Thumb 代码。
  - SVC 264 处，全部是 ARM 态，5 处带条件。LR 已死、用 `SVC_INLINE_BL` 的 248 处；
    LR 活跃、在叶子包装函数里用 `SVC_WRAPPER_B` 的 16 处，同一编号的包装函数函数体都一致。
    没有剩余站点。
  - MRC 127 处：`TLS_INLINE_BL` 123 处；**4 处内联 MRC 之后 LR 仍活跃**（`0x00101D00`、
    `0x0013E9F0`、`0x0031DA5C`、`0x003214B8`），报告里给出警告。按 D9 改用 `TLS_SITE_B`
    逐点跳板，所有站点都已有补丁，分析器退出码为 0。
  - 重定位 34,669 条：`IMG_DELTA` 34,660，`SHARED_CONFIG` 2，`SHARED_PAGE` 7，`APP_HEAP_BASE` 0
    （镜像里没有 `0x08000000` 字面量）。
  - 未解码字节里只有 1 个字像 SVC（`0x002C30F8`，实为浮点数 0.5 夹在数据中），没有像 MRC 的字。
- 门禁测试 `tests/test_analyze_codebin.py`：
  - 手工汇编的合成镜像，每条规则一个用例（内联 BL、带条件的 SVC、叶子包装、`svc; bx lr` 尾部、
    TLS 尾调用、LR 活跃的 MRC、各类指针和 16 位对）。
  - 闸门：应用全部补丁后用 Capstone 逐条检查，必须是等长的 ARM `B`/`BL`，条件码不变，
    目标落在 `[orig_img_end, orig_img_end + 256KB)`，除补丁字以外的字节不变。合成镜像和真实镜像
    （有 `local_assets/game` 时才跑）都通过。
  - `TLS_SITE_B` 的桩也要检查：两条 `bic` 从 SP 算出 Rd，再无条件 `b` 回到站点的下一条。
  - 反向验证：故意丢掉条件码、把 BL 换成 B、改错目标、桩跳回站点本身、桩写错寄存器，
    五种情况都被闸门拦下。
  - `pytest tests` 共 18 项全部通过。
- 补丁格式升到 v2，新增 `PATCH_TLS_SITE_B`（D9）。runtime 已按新头文件重新构建通过。
- 跳板区布局（`tools/codebin/patching.py`）只是验证用的模型。真正的布局由 M2 的 runtime 决定，
  格式只约定"等长 B/BL 跳进跳板区"。

### 2026-12-11 M2

- runtime：`loader.cpp` 读 `E:\oot3d\{code.bin, oot3d.reloc, oot3d.patch, config.ini}`，生成 SVC 桩、
  TLS 桩、逐点桩和包装函数副本，打补丁、重定位、`IMB_Range`，然后输出陷阱标记。`SVC_WRAPPER_B`
  的包装函数先整段复制到跳板区，再把副本里的 `svc` 换成对 SVC 桩的调用，原入口改成跳到副本。
- 宿主数据不能放在 EXE 的静态区：808 上它就在 `0x004xxxxx`，落在原镜像地址范围里（R1），
  陷阱会误报 `MISSED_RELOC`。config 页和共享页改成单独的 chunk。
- 分析器修正（重定位从 34,669 降到 34,330）：
  - PC 相对偏移的字面量（`ldr rX, [pc]; add rX, pc, rX`）不是指针，13 个。
  - 指向函数中间的值多半是常量（比如 IPC 头 `0x00140040`），算低置信度。
  - 代码目标还包括：调用不返回函数之后的那条指令（找到 11 个不返回函数）、SVC 包装函数入口、
    `mov r0, r0` 填充之后的指令。
- HLE 内核：一把全局 `RMutex` 加 `RCondVar` 广播，等待者醒来后重新检查条件。句柄表 1024 项。
- `fs:USER`：`tools/extract_cia.py` 另外导出 `romfs.bin`（IVFC level 3 起的原始 RomFS，
  455,483,392 字节），放在 `E:\oot3d\`。SelfNCCH（归档 3）的文件路径类型 0 读这个文件；
  读 RomFS 时暂时放开全局锁。
- 堆基址：启动代码用立即数 `0x08000000` 设定分配器的堆基址，按 D10 新增 `PATCH_HEAP_BASE_SITE`，
  补丁格式升到 v3。修好之前，fs 读进来的 RomFS 元数据写到了堆 chunk 之外，主线程最终在
  `0x0A4D3FF8` 访问违例；`run_runtime.sh` 当时没摘出 EKA2L1 的 `Access violation` 行，看起来像卡死。
- EKA2L1 内核的两处错误，导出为 `eka2l1-patch/0004`：条件变量唤醒时，互斥量被别的线程持有的话，
  线程会留在就绪队列里，没拿到锁就继续运行；互斥量交接时 `lock_count` 没有置 1。
  表现是模拟器日志里反复出现 `Calling signal with the caller not being the holder`，全局锁失去互斥。
- `config.ini` 新增 `trace_svc=N`：打印前 N 个 SVC（不含 GetSystemTick）的线程、编号、r0–r3 和
  原始返回地址。
- 当前进度：`_start`、全局构造、RomFS 头和元数据读取、4 个线程、APT 初始化流程
  （GetLockHandle、Initialize、Enable、Glance/ReceiveParameter、NotifyToWait、AppletUtility 7）
  都通过，停在 `srv: GetServiceHandle gsp::Gpu`。
- `pytest tests` 19 项通过。

### 2026-12-11 M2 续：服务和区域

- `ipc_router.cpp` 的 `SameName` 比较错了一侧的结尾，`gsp::Gpu` 这类名字会和前缀相同的服务混淆。
- 新服务：
  - `gsp::Gpu`：共享内存、中断转发队列（PDC 中断按 Azahar 语义：计数 ≥ 0x20 后只加
    `missed_PDC0/1`，头部 byte 3 bit 0 表示忽略 PDC，队列满置错误字节）、命令队列（CAS 出队）、
    `gsp-gpu` 宿主线程延迟 500µs 发完成中断、VBlank 线程按帧缓冲更新标志计帧。
    每 300 个 VBlank 打一行 `OOT3D gsp vblanks= frames= command_lists=`；帧数第一次停涨时
    看门狗打印全部线程最近的 SVC、栈上落在镜像里的返回地址和 GSP 最近 16 条命令。
  - `cfg:u`、`dsp::DSP`（DSP RAM 布局按 Azahar，音频目前未启动）、`hid:USER`（GetIPCHandles、
    陀螺仪/加速度计开关和参数，宿主线程每 4273µs 写空的按键和触摸条目）。
  - `APT:U` 补 0x43、0x4B、0x4F/0x50（CPU 时间限制）。
  - `fs:USER` SaveData（归档 4），落在 `E:\oot3d\save\`：未格式化时 OpenArchive 返回
    NotFormatted，FormatSaveData（0x080F/0x084C）建目录，支持 CreateFile/DeleteFile/CreateDirectory，
    OpenFile 返回独立会话，支持 Read/Write/GetSize/SetSize/Flush/Close。
- 分析器：
  - IPC 头字面量：`ldr Rd, =lit` 之后 `str Rd, [Rn, #0x80]`、Rn 来自 TLS 的 `mrc`，算常量（35 个）。
    APT 的 `0x004F0080` 曾被当指针重定位。
  - PC 相对偏移的窗口从 8 条放宽到 16 条：`0x002D04D0` 的 sin/cos 表偏移隔 10 条才 `add pc`，
    被重定位后在 `0x002D0408` 访问违例。
  - 区域相关的规则见 D11–D13。
- 补丁格式 v4–v6（D11–D13）：MAP/AUX 窗口、VRAM 区域和 `REL_REGION_BASE`、LINEAR 区域和
  `REGION_IMM_SITE`。修 VRAM 之前，CPU 在 `0x00141068` 读帧缓冲 `0x1F548314` 访问违例。
- 帧循环在第 84 帧左右停住：nngx 状态显示当前命令列表里 3 个 DMA 已发出、0 个完成。GX RequestDma
  的 VRAM 区间判断跳过了重定位后的目标地址，见 D13。PDC 语义、CAS 出队、延迟完成这几项是排查时
  一起做的，单独都不能解决。

### 2026-12-11 M2 门禁

每次运行前删掉 `E:\oot3d\save\`，`dummy_pad_mb` 写进 `config.ini`，跑完删掉 `config.ini`。

| `dummy_pad_mb` | 时长 | vblanks | frames | MISSED_RELOC / 访问违例 / panic |
| --- | --- | --- | --- | --- |
| 0 | 90s | 3900 | 1801（command lists 9013） | 0 |
| 4 | 60s | 3900 | 1918 | 0 |
| 12 | 60s | 4500 | 2217 | 0 |

- 服务器上约 25 帧/秒。启动经过 APT 握手、GSP、DSP、cfg、hid、ndm、SaveData 格式化和
  `system.dat`（34 字节）的创建、写入、读回、DMA 写入 VRAM 窗口，进入稳定帧循环。
- 分析器输出：重定位 `IMG_DELTA` 34,280、`SHARED_CONFIG` 2、`SHARED_PAGE` 7、`REGION_BASE` 5
  （都是 VRAM），共 34,294；补丁 406 个，其中 `REGION_BASE_SITE` 4、`REGION_IMM_SITE` 11。
- `pytest tests` 26 项通过。
- 下一步 M3：PICA200 命令翻译到 GLES2，GPU 地址按 D13 换算。

### 2026-12-12 M3

- 渲染：标题画面、底屏"按START键"、文件选择、命名确认、开场噩梦过场、德库树对话、标题演示场景都能正确显示。
  服务器上 dynarmic 约 7 帧/秒（runtime 仍是 -O0 构建）。
- 3D 模型的 draw 全部用 topology 3（shader 拓扑）。不开几何着色器时它按三角形列表装配（与 Citra/Azahar 一致），
  之前当成几何着色器图元跳过，画面只剩月亮。
- TEV 第 0 级的 Previous 改为全零，与 Citra/Azahar 一致；纹理的 clamp-to-border 在片元着色器里模拟。
- GPU 物理地址按 D13 换算：VRAM 为宿主地址 − `0x07000000`，线性内存为宿主地址 + `0x0C000000`。
- 宿主线程（GPU、VBlank、HID）统一由 `StartHostThread` 创建：带清理栈（SDK 显示库会 leave，没有清理栈时
  GPU 线程 panic E32USER-CBase 69），并设为进程关键线程。
- 新增服务和 SVC：APT `ReplySleepQuery`、`PreloadLibraryApplet`、`FinishPreloadingLibraryApplet`、
  `PrepareToStartLibraryApplet`、`StartLibraryApplet`、`SendParameter`、`GetAppletInfo`、`IsRegistered`、
  `SendCaptureBufferInfo`；`svcCreateMemoryBlock`；`MapMemoryBlock` 接受 0 字节的块（软键盘的截图缓冲区）。
  存档创建、写入、读回正常，文件选择页显示存档。
- 分析器缺陷：`ldr pc, [pc, Rm, lsl #2]` 跳转表往回找 `cmp` 时，把 `strh` 当成写 Rm 的数据处理指令，
  遇到 `push`、VFP 访存直接放弃，而且只看 8 条。结果 11 张跳转表没有重定位，点"开始"后主线程跳到
  原始地址 `0x0029DD3C` 访问违例。现在按指令类别判断是否写 Rm 或标志位，窗口 48 条，镜像里所有
  `ldrlo/ldrls pc` 表都已识别：跳转表 433 → 444，未解析的间接跳转 511 → 500，指向未解码 .text 的
  低置信度值 130 → 16。重定位共 34,442（`IMG_DELTA` 34,428）。新增单元测试，`pytest tests` 26 项通过。
- 剩下 4 个未重定位的 .text 内的值位于整段未解码的代码里（如 `0x0012F738` → `0x0012F6C4`），留给陷阱运行发现。
- 交互驱动：`scripts/runtime_ctl.sh`（后台启动、按键、触摸、截图）。
- 系统时间：共享页 DateTime 写本地时间，存档显示真实日期（新建后未保存过的存档仍显示 1900/01/01，与游戏逻辑一致）。
- 光晕方框：月亮、娜薇的光晕是四分之一贴图，UV 0..2 加镜像重复拼成整圆。EKA2L1 的 GLES 层把
  `GL_MIRRORED_REPEAT` 当非法枚举，wrap 停在默认值，于是画成四块方框。补丁 0005 修好，准备提交上游。
- 推进到科奇里森林：Link 的树屋、娜薇飞进森林的过场正常显示。
- 游戏内下屏浮层空白：`SetBufferSwap` 的 `active_fb` 只决定地址写进哪组寄存器，LCD 显示 `shown_fb` 那组（与 Azahar 一致）；
  runtime 在 `active_fb` 为 1 时取了右眼地址，下屏右眼地址是 0。修好后下屏 HUD（装备/地图/道具）正常。
- 门禁 7 完成：走出树屋进入科奇里森林，方向键移动，L 键回正视角，触摸“装备”打开装备栏，上屏显示道具说明和 3D 模型。
- 控制 API 的 `Emulated.Stdout` 日志会丢行，判断按键是否送达用截图，不要只看日志。
- `/root/kokiri.sh [N]`（服务器上，不进仓库）：启动会话并按 N 次 A 从标题推进到树屋，约 13 分钟。
- 雾（mode 5）：雾 LUT 的 128 项（bit 0-12 有符号差值、13-23 值，各除以 2047，与 Azahar 一致）预先求值成 256×1 亮度纹理，
  放在第 3 个纹理单元；片元着色器用 `gl_FragCoord.z`（即 PICA 深度，flip 位置 1 时取 1 − z）查表，按系数混合雾色。
  标题画面远处的城堡雾化、近处清晰。GLES2 片元 uniform 最少只有 16 个 vec4，放不下 128 项。
- 纹理上传在激活目标纹理单元之前进行，`glBindTexture` 落在上一个单元上，会把它的绑定换成新纹理。改为先激活。

### 2026-12-12 M4

- DSP 音频（提交 `08e6bf5`）：`runtime/src/audio/dsp_core`（共享内存区域上的 DSP 音频帧，布局和语义按 Citra/Azahar 的 HLE DSP）、
  `audio_out`（DevSound 线程 + 环形缓冲区 + 重采样到 32 kHz）、`dump_audio` 配置项、主机单元测试
  `tests/dsp_core_test.cpp`（`pytest tests` 27 项通过）。
- `ConvertProcessAddressFromDspDram` 在计算地址前就把参数改成了结果码，修好后才有声音。90 秒转储：前 12 秒静音（启动），
  之后标题音乐 rms 1000–5000；帧边界和其他位置的二阶差分均值是 172 和 169，没有边界爆音。日志一次性提示：
  多相插值按线性处理、reverb 未渲染、软削波按饱和处理。
- 实时输出欠载：帧线程本身唤醒很准（约 5.3ms），但等 runtime 全局锁很久（47 秒里 25 秒，单次最长 1.18 秒；
  服务器和 Mac 上一样）。混音改为只拿 DSP 自己的锁、每次唤醒只拿一次全局锁发中断、补帧上限 64 帧后，欠载从约 900/1024
  降到 226/1024 个缓冲区（EKA2L1 的 DevSound 缓冲区是 4096 帧）。仍未解决，见 `docs/handoff-mac.md`。
- 开发迁到 Mac（D15）：`scripts/platform.sh` 提供两台主机的默认值；新增 `scripts/stage_drive.sh`、`scripts/drive_kokiri.sh`
  （取代服务器上的 `/root/kokiri.sh`）。在 Mac 上 runtime 完整构建约 40 秒，`scripts/run_runtime.sh` 通过 attached 模式
  在 iOS 模拟器里正常构建、安装、启动。
- Mac 验证：`scripts/drive_kokiri.sh 40` 走到 Link 的树屋（ekalynx，约 9 分钟）。这一轮 8 分钟里 DevSound 请求的缓冲区不到
  1024 个，远低于实时速度，欠载数据还没拿到。
- Mac + dynarmic JIT：游戏约 23.5 帧/秒；DevSound 稳定后每 1024 个缓冲区欠载 9 个、溢出 0，环形缓冲区水位约 14000 帧（延迟偏大）。

### 2026-12-12 Mac M4 音频复测（D16）

- 旧版长测第 2048 至 11264 个缓冲区累计欠载/溢出保持 77/13，末次水位 7897。
- 抽出 output_ring.h，预缓冲单列、溢出计数改原子读写、修复 16 kHz 下消费量可能越界。
  pytest -q tests 全部 27 项通过，含 100 个不同初始水位下的欠载和恢复。symbian app build --project . 成功。
- runtime 下 SYMBIAN_ATTACHED_TIMEOUT=48 symbian app run --project . 退出 0，
  .symbian/runs/attached-m3yq1fjg/{emulator.log,screenshot.png}。日志含上轮尾部，
  未匹配 panic、access violation、MISSED_RELOC。新版 32000 Hz 双声道，4096 帧，
  仅刷出首个 64 回调采样点，priming=4 underruns=21 overruns=0 fill=161。
  启动仍欠载，未做听感验收。下一步对照 DSP 等锁、补帧丢弃及 DevSound 回调间隔。
- 截图 360×640，AppKit 检查全部像素亮度均不超过 10%，接近黑屏，不能证明标题画面正常。

### 2026-12-12 M4 重启读档与 DSP 时序

- 上轮 attached-m3yq1fjg 常驻日志后续刷到 buffers=448 underruns=36 overruns=126；
  延至首个非零样本启动设备后，448、896 两个检查点均为 25/0。旧的阻塞中断单次实测 1050015 µs。
- 改为 RMutex::Poll 后，在 Mac 执行 xcrun simctl terminate booted com.eka2l1.emulator、
  xcrun simctl launch booted com.eka2l1.emulator（PID 38433），经控制 API 重新 boot RM-807、
  launch 0xE56EBA06。dynarmic，pad_mb=0。右软键、左软键，点 (255,320)、(160,318)，
  左软键关浮层，OK 推进。读取 save00.bin、save01.bin，确认选档后进入游戏；
  重启前后 save00.bin、save01.bin、system.dat 的 SHA-256 前 16 位分别为
  f858171cdb9c11ed、05861d2cde0efab8、50a1e1f832ab39af。本次用已有存档，未覆盖写入。
- 本机证据 ~/Developer/oot3d-local/m4-1212/reboot.log 和同目录 rebootFile.png、
  rebootSelect.png、rebootLoad.png、rebootHouse.png。4200 VBlank / 1630 帧，主动停止。
  1024 次回调欠载 0、溢出 218。未开陷阱，不计入三基址回归。
- 加入水位控制后，约 0.5 秒的超时在初始化期间触发，产生 136 次溢出。延至约 5 秒，
  首次请求后水位上限约 12382 帧时第 448 回调为 7/0（pace12.log）；改为 24576 后
  第 448、512 次为 0/0，第 576 次为 1/0，第 640 到 1024 次为 2/0，最后水位 10468 帧
  （约 320 ms，burst.log）。burstHUD.png、burstPause.png、burstResume.png 记录右软键暂停和返回。
- tools/check_m4_logs.py 接收三份独立重启的 Mac 常驻日志，检查 dyncom、陷阱实际启用、
  三组 pad 和不同基址、帧计数和错误标志。该工具不判定场景覆盖或音质。pytest -q tests 36 项通过。
- 补帧积压超过 64 帧时改为保留最后 64 帧（原先只保留一帧）。重新构建、重启模拟器 PID 44136，
  dynarmic，catch.log 第 1024 回调 underruns=0 overruns=0 fill=15688（约 479 ms），
  未见 PlayError、device stalled、panic、访问违例。catchTitle、catchFile、catchSelect、catchLoad、
  catchHouse、catchPause 截图留在同目录。Mac 输出静音且音量为 0，未修改设置，听感待验。
- 经用户许可，以 EKA2L1 1fc998a29 临时应用 0001、0004、0005，Release 模拟器构建成功。
  已全数撤回，git diff | shasum 构建前后一致 b91e2fa8a5aa51291362814e9b2d2e3e78b14100。
  已安装，cpuBackend=dyncom、jitEnabled=false，SIMCTL_CHILD_OOT3D_TRAP_ENABLE=1。
- scripts/selftest.sh --expect-trap 的 attached-mb2bguwi 截断在 disarmed，脚本返回 1。
  再次 launch 0xE56EBA07 刷出第一轮结尾。selftest.log 第一段 SELFTEST begin 到 end
  共 11 PASS、failures=0，MISSED_RELOC addr=0x00100004，MISSED_TLS orig_pc=0x00100100。
- 实际陷阱运行（dyncom，旧 Poll 方案）pad 0 基址 0x24666000，pad0-stall.log。
  标题、读档、树屋、暂停返回后向下移动，帧数停在 574，VBlank 3000 至 5400 无增长，
  最近 256 个 SVC 都是线程 5 对 GSP 事件 0x100f 的清除和等待。无 MISSED_RELOC，仍判失败。
  补充了日志检查器对结尾连续三次帧数相同的拒绝测试。
- pad 4 基址 0x24A66000，pad4-poll.log。加入看门狗 DSP 计数后，VBlank 300/600/900 时分别混音
  8133/17775/26775 次，中断一直是 132，两个客体区计数停在 0x0088 和 0x0087。已结束该轮以改用阻塞排队的独立中断线程。

### 2026-12-12 10:50 用户要求暂停，M4 未通过

- D18 独立中断线程，dyncom pad 12 基址 0x25266000，irq12.log，VBlank 300/600/900
  中断 369/574/744，恢复提交。1024 回调欠载 629、溢出 0。开场过慢，停止换定点版。
- D19 定点 -O2，pytest -q tests 37 passed，Symbian 构建成功。dyncom pad 0 基址 0x24666000，
  fix0.log 第 1024 回调欠载 554、溢出 0，1500 VBlank / 332 帧。暂停于开场对话。
  本轮未验证出口。所有诊断轮均不能当完整门禁。当前版未做 dynarmic 听感验收。
- 更正 D19 的 SDK 判断：单传 -mfpu=vfp 会被拒，但支持 SYMBIAN_TARGET_FPU=vfpv2。
  切换 preset 后复现缓存错误，最后一次构建失败，SDK 仓库已有失败测试，详见 handoff-mac.md 顶部。
  已停自动输入、恢复 config.ini 和 dynarmic，确认 session none。未提交。

### 2026-12-12 SDK FPU 缓存修复与 VFPv2 复测

- 用户允许直接修改现有 `~/Developer/Repo/symbian-platform`，没有建立额外工作树。
  在 `symbian/toolchain/cmake/symbian-arm.cmake` 增加缓存刷新逻辑，仅替换 SDK
  生成的 `-mfpu=(none|vfp|vfpv2) -mfloat-abi=(softfp|soft)` 参数对，保留用户参数。
  新增 `symbian/tests/test_fpu_reconfigure.py`，覆盖 `none → vfpv2 → vfpv2 → none`。
  SDK 测试与 graphics configuration 共 30 项通过，已同步到本机 SDK 和 CLI。
- runtime preset 选择 `SYMBIAN_TARGET_FPU=vfpv2`。现有构建目录重新配置成功，
  `CMAKE_CXX_FLAGS` 为 `-mfpu=vfpv2 -mfloat-abi=softfp`，音频热点含 `-O2 -marm`。
  `symbian app build` 成功，pytest 37 项通过。
- VFPv2 runtime 在 dynarmic JIT 的 RM-807 运行约 90 秒，900 VBlank / 376 帧。
  前 384 个 DevSound 回调均 underruns=0、overruns=0，未见 MISSED_RELOC、panic 或 FATAL。
  系统输出保持用户原来的静音状态。
- M4 仍未完成 dyncom 三基址全流程和真听感验收。SDK 修复解决的是构建缓存问题。

### 2026-12-12 VFPv2 三基址场景回归

- 直接在现有 SDK 工作树执行 `pytest -q symbian/tests/test_fpu_reconfigure.py symbian/tests/test_graphics_configuration.py`，30 passed。本仓库 `pytest -q tests` 37 passed。
  原 build 目录 `cd runtime && symbian app build --project .` 成功。
  `llvm-readelf -A` 的 Tag_FP_arch 为 VFPv2，E32 标志 0x12100028，编译库和安装副本的
  EXE SHA-256 均为 `945dea7631c103a9f68a5ac4d8df5d09fdae0c191092b5414faa35bcca126a48`。
  本节数据属于加入虚拟按键前的版本。证据根目录为 `~/Developer/oot3d-local/m4-vfp-1212`。
- 本机 EKA2L1 Release，PATCH /v1/config 设 dyncom 和 jitEnabled=false，每轮彻底终止进程，
  `SIMCTL_CHILD_OOT3D_TRAP_ENABLE=1 xcrun simctl launch booted com.eka2l1.emulator`，
  POST /v1/devices/rm-807/boot，再 POST /v1/apps/0xE56EBA06/launch。
  结束前主动关闭 session。按最后一次打印计数，末段日志可能因缓冲而不完整。

| 常驻日志 | pad | 陷阱基址 | VBlank / 帧 | DevSound 回调 / 欠载 / 溢出 |
| --- | ---: | --- | --- | --- |
| p0-forest.log | 0 | 0x24666000 | 9900 / 2637 | 4096 / 9 / 0 |
| p0.log | 0 | 0x24666000 | 16200 / 4655 | 6144 / 21 / 0 |
| p4.log | 4 | 0x24A66000 | 11100 / 3025 | 4096 / 26 / 0 |
| p12.log | 12 | 0x25266000 | 10200 / 2784 | 4096 / 27 / 0 |

- `tools/check_m4_logs.py "$OUT"/p{0,4,12}.log` 和将首项换成 p0-forest.log 分别通过。
  0 MISSED_RELOC、0 MISSED_TLS、0 未实现客体 SVC/IPC 崩溃、0 panic、0 access violation。
  Service.Window 的 Unimplemented ClOp 0x77 来自模拟器窗口服务，后续有连续渲染和成功存读档。
  DevSound 无 PlayError。dynarmic.log 同二进制 3072 回调 0/0，边界均差 397，对照 399。
  Mac 静音，未修改音量，尚未听验，dyncom 存在欠载。M4 整体待验，未进入 M5。
- 用户明确允许使用测试存档。原始两槽及 system.dat 备份在 original-save/。
  第一槽直接游戏内从树屋走出到森林并保存，save00.bin 摘要前 16 位从 f858171cdb9c11ed
  到树屋 66fa9bb73b55968d，再到森林 0c066d18eaa98d3b。第二、三槽由这个森林存档复制改出。
  第一组分两次启动，第二、三组各一次，换档均由游戏内返回标题完成。各组都从时光神殿走经城邑、
  城门到平原。场景覆盖不含被跳过的剧情。三组存档均通过本地 CRC 复核。
- 截图在证据目录，扩展名 png。pad 0 见 p0bcheck、p0forest、p0forestSave、p0deku4、
  p0dekuHud、p0fieldName、p0fieldPause、p0itemUpper、p0showB、p0itemSaved。
  pad 4/12 分别以 p4/p12 为前缀，见 atitle、walk、read、pause、save、forestWalk、
  forestSave、market、fieldName、fieldSave。角色移动和场景文字均可见。森林及平原的
  游戏内保存场景号分别是 0x55 和 0x51。标题和户外偶发三角形遮挡，下屏道具槽图标缺失。
- 快捷槽的游戏内写入顺序为 p0-item-game.bin 空瓶、p4-item1.bin 红药水、p12-item1.bin
  空瓶。相邻两组间重启模拟器，分别见 p4read、p12read。最后一组停机后换用新输入版
  dynarmic 再读第二槽，uiItemRead 仍是空瓶，uijoint 同时收到虚拟摇杆和 L，uirelease 回中，
  uiPause 为触屏暂停，uiHide 为收起按键。存档目录已复原，测试进度另存本机证据目录。

### 2026-12-12 M3 触屏与着色器验收

- 两条 SPEC §4 M3 门禁均通过。Mac 上的 EKA2L1 模拟器、RM-807、dynarmic。
  证据在 `~/Developer/oot3d-local/m4-vfp-1212`，下称 `$OUT`。带触控和 PICA 扩展的
  forest-ui.exe 的 SHA-256 为 `40a0b1b9d28a6d76fa2be0032245bd5b393c2596344c521acaed17772584673e`。
  final.log 记录 6300 VBlank、3029 帧、2048 次音频回调，欠载和溢出均为 0。
- 纯触控从标题到第一槽树屋，摇杆和 L 同时按下后走出门，进入科奇里森林并移动。
  左下双屏键打开下屏，触摸装备，侧边 B 退出。触摸视角进入第一人称，摇杆转动，A 退出。
  右下眼睛收起按键再恢复，Start 暂停，B 继续。截图依次为 finalTitle1、finalLogo、finalFiles、
  finalSlot、finalHouse、finalBoth、finalForestName、finalMoved、finalRealHUD、finalEquip、
  finalClosed、finalEyeTop、finalCameraPan、finalCameraEnd、finalHidden、finalPauseBottom、
  finalResume 和 finalEnd，扩展名 png。输入状态及实际键位见 D22 和 README。
- `tools/validate_shaders.py` 增加可重复的 `--log`，核对每次启动从 0 递增的程序编号、
  同名源码一致性和每个键的顶点及片元两份文件，再用 glslangValidator 校验，另查禁用宏和精度。
  p0-forest、p0、p4、p12、fx、ui、ux、demo、dynarmic 九份日志与 trap-shaders、
  demo-shaders 合并核对，117 个不同程序，234 个不同文件名，含重复共 324/324 通过。
  新版 `TMPDIR="$OUT/validation" tools/validate_shaders.py --log "$OUT/final.log" "$OUT/final-shaders"`
  为 60 个程序，120/120 通过。无语法错误和带参宏。后续新增场景仍要连同其程序日志复查。
- D23 扩展用合成寄存器命令、光照与雾表、几何直通和生成的 ES 1.00 源码做主机测试。
  现有 AQEW 路线未证明每种扩展的视觉效果。用户确认偶发三角形遮挡或缺口源于 iOS 模拟器，暂时忽略。部分下屏道具图标不可见，
  上屏模型、文字、选中和实际存档可核对。未做 Nokia 808 画面或多点输入验证。

### 2026-12-12 M4 新版三基址复测（D24）

- 同一份含虚拟摇杆和按键的 EXE，SHA-256 为
  `fadbf10b5fd199ed9c0e3227aa93a8478b3f3c4204e5a50bf2d44d0c89ccad95`。
  原地构建和安装副本一致，ELF VFPv2，E32 0x12100028。项目 41 项、SDK 两组 30 项通过。
  在 0 MB 德库树读档转场，设备线程用 Poll 时 a0.log 未能补帧，限时等待后 b0.log 仍有 4 次欠载，
  预留下一次请求后 c0.log 仍有 3 次。最后单独提高混音线程优先级，以下为三次全新启动的实际记录。

| 日志 | pad MB | 陷阱基址 | VBlank / 绘制帧 | 最后回调数 | 欠载 / 溢出 | 补帧 / 锁超时 | 跳帧 | PCM 跨块 / 块内均差 |
| --- | ---: | --- | --- | ---: | --- | --- | ---: | --- |
| d0.log | 0 | 0x24671000 | 21300 / 5689 | 9216 | 0 / 0 | 3575 / 0 | 415 | 319 / 318 |
| d4.log | 4 | 0x24A71000 | 12900 / 3499 | 5120 | 0 / 0 | 1674 / 0 | 416 | 338 / 331 |
| d12.log | 12 | 0x25271000 | 11400 / 3100 | 5120 | 0 / 0 | 1362 / 0 | 380 | 492 / 490 |

- `tools/check_m4_logs.py "$OUT"/d{0,4,12}.log` 通过。无 MISSED_RELOC、MISSED_TLS、未实现 SVC/IPC
  崩溃、FATAL、panic、access violation、PlayError 或设备停顿。跳帧指追赶上限外跳过的 DSP 时钟帧。
  每 1024 次回调定期记录，最后一个检查点之后的尾段没有精确计数。混响效果仍有未渲染提示。
- `TMPDIR="$OUT/validation" tools/validate_shaders.py --log "$OUT/d0.log" --log "$OUT/d4.log" --log "$OUT/d12.log" "$OUT"/d{0,4,12}-shaders`
  合并 97 个程序，582/582 通过，各自 194/194 通过。同名文件一致。
- 每组均按 D21 使用已有 AQEW 测试副本。标题、选档后实际进入德库树并移动、调整快捷道具、暂停保存，
  回到标题进第一槽树屋，用摇杆和 L 双指操作后走到森林、移动并保存。第三槽从时光神殿走到城邑、
  城门、平原，移动并保存。0 MB 组在城邑经历游戏结束并继续，额外核实城邑 0x22 和城门 0x1D。
  4 MB 第一次操作停在道具菜单，重新操作并核实存档后才继续。
- 截图文件名前缀为 d0、d4、d12。通用后缀为 title、slot2、walk、multi、recenter、forestWalk、
  forestSave、temple、market2、fieldRun、fieldHUD、fieldPause、fieldSave。d0read 是红药水，
  d0-item.bin 卸下，d4read 重启后为空，d4assigned 和 d4s2 装上并保存红药水，d12read 重启读出红药水，
  d12save 卸下并保存。三组各自的 -item.bin、-forest.bin、-field.bin 共九份 CRC 全通过，场景分别为
  0x00、0x55、0x51。测试目录已归档至 `$OUT/d-save`，原始存档和配置已逐文件比对恢复。
- 同一 EXE 在 dynarmic 复查原始两槽，lastjit.log 为 2100 VBlank、957 帧、640 次回调 0/0，
  45 个程序、90/90 份着色器通过。lastjitFiles、lastjitHouse、lastjitDual、lastjitRelease、
  lastjitHidden、lastjitReturn、lastjitPause、lastjitBack、lastjitEnd 记录触屏选档、移动、
  双指与回中、显隐、暂停和返回。停止后再次比对原档和 config.ini，无差异。RM-807 已重新启动，
  dynarmic、JIT 开启、无陷阱、无活动游戏会话，最新 EXE 已保留。
- M4 三基址场景、陷阱和重启读档已验。Mac 输出为静音、音量 0，未更改音量。
  还要实际试听背景音乐与效果音，确认无明显爆音或断续。混响尚未渲染，软削波用饱和替代，
  多相插值用线性插值近似。未进入 M5。

### 2026-12-12 Nokia 808 试用包 0.4.1（D25–D27）

- 以下 `$PHONE` 为 `~/Developer/oot3d-local/m4-phone-1212`。交付目录 `$PHONE/Nokia808`，
  内有 [部署说明](../DEPLOY.md)、签名安装包、E/oot3d 的四个必需文件和 SHA256SUMS。无游戏存档或配置。
  `shasum -a 256 -c SHA256SUMS` 五项通过，四个资源也分别与 RM-807 测试副本一致。
- `scripts/phone_build.sh "$PHONE/release"`，ELF 为 VFPv2，E32 flags 0x12100028，UID3、SID
  和包 UID 均为 0xE56EBA06，capabilities 为 0。SDK 生成四项载荷，运行时、两份注册资源和图标。
  `python -m pytest -q tests` 51 项通过，覆盖签名和篡改、音量键、软削波、插值、延迟和混响脉冲响应。
- `OoT3D-0.4.1.sisx` 为 910944 字节，SHA-256 为
  `f19ae79c138e7733ffbb9b5b725c51a5a898566e57f56309f8cf4cc93e2ff563`。
  `tools/phone_sis.py --verify-only --identity ~/.symbian/signing/oot3d-phone "$PHONE/release/sdk/oot3d.sis" "$PHONE/Nokia808/OoT3D-0.4.1.sisx"`
  校验通过，目标为 0x20022E6D、0x2003A678、0x2003AB64。
- 模拟器 RM-807，dynarmic JIT，pad 0，`POST /v1/apps` 覆盖安装返回 ok（install.json）。
  `cmp` 确认安装后 EXE 和构建产物相同，SHA-256 为
  `c6fbcdb814139184104201f6dcfa1256a6362ead59395dfcff6a883c978d9244`。
  与 D24 三基址版不同，本次没有重跑该版的全部 dyncom 场景。
- 首轮 handset.log 无 config.ini，存档起初为空。见 fTitle、fLogo、fFiles、fName、fCheck、fSaved。
  自动格式化 `E:\Private\E56EBA06\save\`，创建 system.dat 34 字节、save00.bin 5340 字节，
  从游戏内确认名字、保存完毕，CRC 通过，场景 0x34。运行时不探测或导入旧路径。
- RemCon 监听初始化状态 0。窗口扫描码 0xA3、0xA2 经控制 API 触发，DevSound 日志依次
  6、5、4、3、2、1、0、1、2、3、4、5、6，见 fDown、fMute、fFade、fUp、fNormal。
  输出为 32000 Hz 双声道，末次打点 1500 VBlank、659 帧、448 次回调，欠载、溢出和补帧超时均 0，
  DSP 追赶跳帧 739。Mac 保持静音，尚未实测 Nokia 808 上 RemCon 物理按键与听感。
- 道具页用两轮临时诊断版复现。icon.log 轮流禁用深度与模板、剔除与裁剪，grid.log 分别试过固定颜色、
  直接纹理和固定深度，均未恢复下屏图标。gGrid、gFinal 可对照空槽和上屏药水内容。两个临时诊断版均不交付。
- 完全重启 EKA2L1 后用同一个已安装的 EXE，打开 dump_shaders。handset-read.log 和 rFiles、rSlot
  显示刚才创建的一槽，rGame、rClear、rVolume、rIntro 显示开场、隐藏触控、音量 7 格和进入树屋镜头。
  重读前后 system.dat、save00.bin 完全相同，CRC 通过。末次记录 2100 VBlank、950 帧、704 次回调，
  欠载、溢出及补帧超时均 0，DSP 追赶跳帧 632。两次日志均无 MISSED、panic、访问违例、FATAL、
  PlayError 或设备停顿。模拟器自身报 Service.Window 未实现 0x92、0x77，未导致客体 SVC/IPC 中止。
- `TMPDIR="$PHONE/validation" tools/validate_shaders.py --log "$PHONE/handset-read.log" "$PHONE/handset-read-shaders"`
  核对 50 个程序，100/100 份 GLSL ES 1.00 通过。主机 DSP 测试另以 AddressSanitizer 和 UBSan 编译执行，通过。
  测试档已另存 handset-save 和 handset-read-save。原始两槽与 system.dat 已放到模拟器 E 盘私有目录，
  与 original-save 逐文件比对一致。config.ini 已还原，未留公共存档目录。已安装试用包，模拟器恢复 dynarmic JIT 待机。
- 按用户要求将本机验收副本放到 `~/Downloads`。资源包 `oot3d.zip` 为 304754401 字节，
  顶层为 `oot3d/`，仅含四个资源文件。逐项解压读取并与 SHA256SUMS 核对，另放的
  `OoT3D-0.4.1.sisx` 同样通过校验。

### 2026-12-12 下屏道具修复（D28）

- 本轮目录同上。临时采集代码已撤回，zraw-shaders 下的 24 批数据仅留本机。CPU 回放每六个顶点取前三个，位置含 NaN 的样本从 201 降到 0。新增合成 RCP、MUL 回归。项目 51 项通过。
- RM-807 dynarmic 的修复版 EXE SHA-256 为 `ca4b06a04319208d7a139f53534279fefb6e49af4c3ae255978d883d7c205d39`。zzSlot、zz2、zzItems、zzPotion、zzRead 核实选中框、陶笛、瓶子、红药水及上屏说明。zfixed.log 无 panic、访问违例、FATAL、MISSED 或 PlayError，末次回调 512 次，欠载溢出均为 0。60 个已记录程序均有成对文件，zfixed-shaders 122/122 通过 ES 1.00 校验。
- 原始私有存档、配置已还原，模拟器保留修复版 EXE，已重启待机。Downloads 原版 SISX 未变。当前仅实测下屏道具路径，未重做全场景和真机验收。
- 随后已同版本替换 Downloads/OoT3D-0.4.1.sisx，D28 新包 SHA-256 为 `c32af6f8566614d8595bd0fe6f666717c60b398fac42e8f995844285bd1d64d6`。核对内嵌 EXE、签名和三项兼容声明通过。新包归档于 $PHONE/d28，Nokia808 仍是旧包。

### 2026-12-12 真机黑屏关机反馈

- 用户报告 808 启动数秒后黑屏、卡住并关机。原因未确定，暂缓启动完整游戏。独立 bootcheck 项目与游戏不同 UID 0xE56EBA08，签名时使用该 UID，保留三项兼容目标。Downloads/OoTCheck.sisx 的 SHA-256 为 `d2f61b8b527bdabe0bc17fe5a7c6fa179f6d4f337cfe035c1048d96f5771575f`。
- RM-807 模拟器安装并启动 ootcheck，E:\ootcheck.txt 最后一行 PASS 0，证据在 m4-phone-1212/check1。仅核对文件大小、启动时内存预留和 6 MiB 显存模拟区提交及清零。无窗口、图形、代码加载、音频或存档操作。等用户真机日志后决定下一项隔离测试。
- 真机返回的 ootcheck.txt 与 check1/simulator.txt 逐字节一致，PASS 0。仅验证初始内存路径和文件大小，未覆盖后续 27+37 MiB 堆增长。用户报告满电，其他 3D 游戏正常，故障后需要手动开机。
- 独立 gpucheck（ootgpu，UID 0xE56EBA09），Downloads/OoTGPU.sisx，SHA-256 为 `2105c0bac5ebc03febf9e41a28077c79039f5fe0123be528600cf5e811b33282`。RM-807 模拟器安装、运行、退出通过，gpu1/simulator.txt 记录窗口、GLES2、合成着色器、单色纹理、Swap 和清理，PASS 0。等真机 E:\ootgpu.txt，不运行游戏。
- 真机 ootgpu.txt 与 gpu1/simulator.txt 逐字节一致，swap、release、PASS 均为 0。模拟器 gpuframe.png 为青绿色。真机颜色未确认，未覆盖复杂渲染。
- bootcheck 0.2.0 沿用 UID，Downloads/OoTCheck2.sisx SHA-256 为 733d8596ede9da380f3cb290f810005a0f96506922703d3ef00e945313a1c637。按 m4-vfp-1212/final.log 的 ControlMemory 顺序，保留原检查分配，追加 27 MiB linear 和 37 MiB heap 的 Adjust、FillZ。每次分配前按剩余申请量另留 48 MiB 余量，不足记 SKIP_low_ram 并退出。RM-807 模拟器覆盖安装并正常退出，check2/simulator.txt 为 PASS 0，三次 free_bytes 均为 268435456，不能据此推断真机可用量。等真机 E:\ootcheck2.txt。
- 用户确认 OoTGPU 在 808 上实际显示青绿色。真机 ootcheck2.txt 以 PASS 0 结束，除 free_bytes 外与模拟器一致。依次为 305348608、305324032、305283072，净变化仅 65536 字节。已核对检查程序 ELF 中 Grow 调用 Adjust 和 FillZ。无法据此确定物理驻留量或完整游戏峰值。
- bootcheck 0.3.0，Downloads/OoTCheck3.sisx SHA-256 为 209998154fd298c9b79798abcb051d615f1020439f4170fd7e51f45277c48416。新增 CreateLocalCode(0x50E000)、合成数据和 IMB_Range，不执行代码区。代码区、27 MiB 和 37 MiB 均每 4 KiB 写一个独立标记，全部写完再回读。RM-807 模拟器覆盖安装、PASS 0、正常退出，见 check3/simulator.txt。待真机 E:\ootcheck3.txt。
- 808 的 ootcheck3.txt 为 PASS 0。与模拟器相比仅四个 free_bytes 数值不同，依次为 305856512、305852416、305823744、305782784。代码区、27 MiB 和 37 MiB 三组标记同时保留并逐页回读成功，IMB_Range 已返回。72 KiB 的计数变化不能用于估算实际物理占用，仍未测试代码区执行和完整启动。
- bootcheck 0.4.0，Downloads/OoTCheck4.sisx SHA-256 为 2f871ad4c604aca5b20a1e8c4a5203e157dcf3fc8fa023d7ce5ab4edff3c3bd1。SDK 限定源文件在项目内，bootcheck/cpu.cpp 单独取自 M0 自检，跳过故意访错和 TPIDRURO。逐页验证后运行固定的 ARM 测试，覆盖代码区执行、读数据、重写并同步、独占访存和双线程槽位栈 TLS。RM-807 模拟器覆盖安装后各项为 0，PASS 0 正常退出，见 check4/simulator.txt。待真机 E:\ootcheck4.txt。
- 真机 ootcheck4.txt 末行为 PASS 0。忽略四行 free_bytes 后与 check4/simulator.txt 完全相同。固定 ARM 代码执行、同区读数据、改写并同步、独占访存与双线程槽位 TLS 均通过。未覆盖实际游戏指令流、长期并发和音频设备。
- bootcheck 0.5.0，Downloads/OoTCheck5.sisx SHA-256 为 dbb3175cf304b3705f850159387bb6e479ca5ef9760cb3234b7df1f38372ae3e。保留前轮内存和 CPU 检查，主线程新增 DevSound、RemCon 注册、PCM16 配置和 8 个静音缓冲区，异步等待有 8 秒定时器。未测实际按键、混音、游戏多线程并发。RM-807 模拟器覆盖安装后 remcon、eight_submitted、audio_exit、PASS 均为 0，正常退出，见 check5/simulator.txt。待真机 E:\ootcheck5.txt。
- 真机 ootcheck5.txt 以 PASS 0 结束，忽略四行 free_bytes 后与 check5/simulator.txt 相同。RemCon 注册、DevSound 初始化、PCM16 配置、8 次静音缓冲区提交与清理均返回成功。没有验证真实混音、按键回调或与图形并发。
- bootcheck 0.6.0，Downloads/OoTCheck6.sisx SHA-256 为 203e62126db762695e4bf6eb585da4fb1e8f45bc3800c852d9535073f4caecf0。此版仅流式读取 E:\oot3d 下四个文件，核对大小和 CRC32，每 32 MiB 写进度。Downloads/oot3d.zip 中央目录 CRC32 与 Nokia808/E/oot3d 和模拟器目录逐文件实算值一致。RM-807 覆盖安装后四项校验通过并正常退出，见 check6/simulator.txt。待真机 E:\ootcheck6.txt。
- 真机 ootcheck6.txt 与 check6/simulator.txt 逐字节一致，PASS 0。四项 CRC32 均匹配 Downloads/oot3d.zip，code.bin 3afa6ab9、oot3d.patch b6ff7be2、oot3d.reloc a8f39707、romfs.bin 9d1df062。无需因本轮结果重新传输数据。
- bootcheck 0.7.0，Downloads/OoTCheck7.sisx SHA-256 为 3add638bda3bc633384569e90986947c5d2bb42f4c95927ce2267e9a422f5f35。复用 0.5 内存和 CPU 检查，保留分配，图形线程循环绘制青绿色纹理，主线程提交 8 个静音缓冲区。要求至少一次 Swap 在播放期间完成。RM-807 覆盖安装后 swap_during_audio、audio_exit、gpu_exit、combined、PASS 均为 0，正常退出，见 check7/simulator.txt。无游戏代码执行、实际场景渲染或混音。待真机 E:\ootcheck7.txt。
- 808 的 ootcheck7.txt 以 PASS 0 结束，除 free_bytes 外与模拟器一致。swap_during_audio、eight_submitted、audio_exit、release、gpu_exit 和 combined 全部为 0。已确认静音期间基本绘图能并发刷新，不能据此推断复杂 GPU 工作负载或关机原因。
- bootcheck 0.8.0，Downloads/OoTCheck8.sisx SHA-256 为 e6489e75c314cb8eda6666cfed462fdd2d9c19d5bab9b9779be6d6dc46311f1b。追加 288×288 RGBA4444 和两张 RGB565 纹理分配，用合成色块测试 480×400、240×320 两个 RGBA 离屏目标和深度附件，逐个回读中心像素并合成显示。RM-807 使用 depth24_stencil8，两次 pixel 0，音频并发刷新与清理 PASS 0，正常退出。见 check8/simulator.txt 和 check8frame.png（橙色和青绿色各半）。待真机 E:\ootcheck8.txt，仍未执行游戏。
- 808 的 ootcheck8.txt 以 PASS 0 结束，两个离屏目标 complete、pixel 均为 0，并发和退出正常。除内存数字外唯一差异为真机 depth16、本地模拟器 depth24_stencil8。无真机肉眼颜色反馈。此检查没有执行模板测试，不能据此判断模板路径是否正常。
- 用户授权向 raff 上传成品 SISX 与数据做一次复现。仅用 /root/oot3d-local（700），独立测试盘，未修改原 qembian-808 实例。SISX 与 D28 一致，下载 zip SHA-256 9c9056b7649ea0f7e5f1eeaebb1aa10558a25e8bc5c42c366c17dc4376efdc1e，E 盘四文件回读 SHA-256 与 Nokia808/SHA256SUMS 一致。C 盘为固件 UDA 副本，按 SDK 清单放置并核验 SISX 内四个文件，跳过安装器。原实例运行游戏之前已反复出现 akncapserver 和 tsfswserver 故障，不能算作复现。
- 按用户要求停止原 qembian-808 服务，原盘保留。独立 oot-qembian 在 RM-807 113.010.1508 上从菜单实际启动 D28。首次启动向导阶段已见相同 akncapserver 异常。游戏加载 406 patches / 34442 relocs，base 0x30c00000，两个 GPU 目标、RemCon status=0、32000 Hz 双声道，vblanks=2100 frames=101 command_lists=506。截图确认月夜开场。启动后未见游戏 panic、FATAL、MISSED_RELOC 或整机关机，QMP 确认 running 后手动 quit，两个实例均 inactive。仅一次启动复现，未听验。qembian 走 host GL 和 packed depth-stencil 1，与 808 depth16 不同，不能排除真机特有问题。证据为 Mac 的 m4-phone-1212/raff/{intro.png,oot3d.log}，远端 /root/oot3d-local/serial.log。远端测试目录约 978 MiB，磁盘剩余 1.5 GiB，未删除文件。
- OoTCheck 0.9.0 继续用检查包 UID 0xE56EBA08。仅在 $PHONE/check9/project 复制 runtime 源码做诊断构建，无新工作树，正式 runtime 和游戏包不变。替换为检查入口，在图形线程启动、纹理、读取、补丁、重定位、IMB 和清理阶段将进度写入 E:\ootcheck9.txt 并 Flush。LoadImage 后停止 GPU 并等待线程退出，不调用 StartMainThread，不启动游戏和存档。Downloads/OoTCheck9.sisx SHA-256 为 25c6299d0ec0794fef09d42b0d4d2e65a2b53651f49d293173d596f1a0b618ae。RM-807 模拟器覆盖安装并启动，406 patches、34442 relocs、sync_done、load_result 0、gpu_stopped 0、PASS 0，session exited。check9/{simulator.txt,emulator.log} 未见进入 _start、panic、access violation 或 MISSED_RELOC。待真机日志。
- 808 回传 ootcheck9.txt，PASS 0。与 check9/simulator.txt 仅 depth16 和基址不同，真机 base 852492288（0x32D00000），406 个补丁、34442 个重定位、sync_done、load_result 0、gpu_stopped 0。实际图形初始化及镜像加载在该独立进程内完成。尚无证据表明真机问题必然发生在某个模块。
- OoTCheck 0.10.0 沿用检查包 UID 0xE56EBA08，在 $PHONE/check10/project 基于第九版诊断源构建。Downloads/OoTCheck10.sisx SHA-256 为 ae415da65bc5a80af5ba85641b89beb426670aee4e6e2276b008875660648867。加载后初始化内核与服务，进入客体主线程，记录 SVC，首次请求创建客体子线程时停止 GPU 并退出。模拟器覆盖安装后两次分配 28311552 和 38797312 均成功，第 11 次 SVC（8）记录 first_thread_request，gpu_stopped 0、allocations 2、PASS 0，session exited。check10/{simulator.txt,emulator.log} 未见启动客体子线程、panic、access violation 或 MISSED_RELOC。待真机 E:\ootcheck10.txt。
- 808 的 ootcheck10.txt 为 PASS 0，基址 0x32D00000、depth16。除这两项外与 check10/simulator.txt 相同。实际进入主线程后，前 11 次 SVC 顺序相同，27 MiB 与 37 MiB 分配返回 0，第 11 次请求创建子线程，检查按设计在创建前停止。
- OoTCheck 0.11.0 沿用检查包 UID，在 $PHONE/check11/project 放行客体线程，记录线程入口、GSP 注册、命令类型与列表处理。在首次进入 gpu::Draw 时记录 first_draw_request 并结束检查进程，不执行该次绘制。进入内核前启动 45 秒进程内超时线程。Downloads/OoTCheck11.sisx SHA-256 为 54623190e005b1eecb2f2c6e5e02f64294861999d890f796b06040bcb3aaa02c。模拟器覆盖安装后线程 2–8 均进入，list_end 1、list_begin 2、first_draw_request 0、PASS 0，session exited。check11/{simulator.txt,emulator.log} 未见 panic、access violation、MISSED_RELOC 或游戏渲染目标创建。待真机 E:\ootcheck11.txt。
- 真机 ootcheck11.txt 为 PASS 0。depth16、base 0x32D00000。线程 2–8 全部进入，GSP 注册成功。与模拟器相比，first_gsp_type 3 记录在 list_end 1 前，两者来自不同线程。第二批命令进入 first_draw_request 后按设计停止，未执行该次绘制。
- OoTCheck 0.12.0 在 $PHONE/check12/project 放行首次游戏绘制。模拟器首次检查在 uniforms 1282 主动中止，逐项检查定位到 uniform_constant 1282（见 first、second 下的 simulator.txt）。按 D29 同步修改 runtime 和检查包，pytest -q tests 为 51 passed。覆盖安装修正版本后实测 u_const 1、c 94、uniform_constant 0、elements_ready 0、draw_returned 0、finish_done 0、PASS 0，session exited，见 check12/simulator.txt。Downloads/OoTCheck12.sisx SHA-256 为 acc64e1c4fdaf8902723b00d40bdad2b74f08f49f7a9d5ed97100a7672b83ae3，签名与兼容声明验证通过。未替换正式 SISX。待真机 E:\ootcheck12.txt，尚未确认真机关机原因。
- **真机暂停复测**。用户反馈 OoTCheck12 关机，随后确认 OoTCheck11 也会偶发关机。12 的真机日志 910 字节、67 行，与此前 11 成功日志的前 910 字节完全相同，止于 thread_entry 8，无 list_begin 2、draw_begin 或 PASS。线程入口只证明已执行到记录点，无法推出故障线程。11 在首次 PICA Draw 入口即终止，故 12 的着色器上传、实际游戏绘制和 glFinish 并非两版故障的必要条件。还须核对发生关机那次的 11 日志，不能拿早前 PASS 代替。两版均已有 GL 窗口、命令处理、DSP 定时和多线程路径，不能仅凭尾行确定原因，异常关机可能丢失末尾写入。
- 仅本地 $PHONE/check13/project 对 12 强制 depth16 并补采属性，未向真机交付。RM-807 模拟器首绘制 stencil_requested 0、两组顶点和索引地址均 4 字节对齐、4 个索引最大值 3、finish_done 0、PASS 0，见 check13/simulator.txt。未模拟真实驱动或整机供电，不能推定真机安全。
- 已核对用户补发的 11 版关机日志。与 12 版关机日志逐字节一致（67 行、910 字节，SHA-256 8ff08de47eea065997449296fcfd0b03789035b2108a7813d18623a900e459d9），同为 11 版成功日志的前缀。thread_entry 8 在切到客体栈之前记录，不能据此确定 8 号线程已经执行客体指令或导致关机。
- 仅本地 check14/project 从 11 版增加线程首次 SVC、首次 IPC、HID、DSP、显示和队列检查点。RM-807 模拟器三次均 PASS，见 $PHONE/check14/run{1,2,3}.txt。三次 first_mix 均早于 thread_entry 8，随后有线程 8 首次 SVC、HID 启动、present_begin、present_end，再到 list_begin 2 和 first_draw_request。第 3 次 list_submit 2 发生在 present_begin/end 之间。Presenter::Draw 会调用 PadOverlay::Draw，不能以未到首个 PICA Draw 排除窗口绘制。真机未观测这些中间点。下一步优先在本机隔离首次 Present 的屏幕上传、虚拟按键绘制和 Swap，检查并发顺序。保持真机停测，不将本地 13/14 版交付。
- 2026-12-12 仅本机 EKA2L1 RM-807。$PHONE/check15/mode{0..5}.txt 分别为正常、跳过 Present、跳过屏幕、跳过按键、跳过交换、交换前延时 100 ms。六组均到 first_draw_request 并 PASS，队列峰值最多 3/64。未复现整机关机。
- check16/mode{0,3,5}.txt 三组都进入等待，未观测到等待中关闭句柄。上屏 400×240 RGB8 共 288000 字节均为零，模式 3、5 跳过黑屏上传后仍 PASS。修复等待期间对象引用，新增最后句柄关闭、重复对象及空列表测试，check16/tests.log 为 52 passed。见 D30。
- check17/{first,second}.txt 两次均 black_top_skipped 0、present_end 0、first_draw_request 0、PASS 0，停在实际 PICA 绘制前。$PHONE/first17.png 确认黑底上摇杆和按键可见。check17/emulator.log 首轮未见 panic、access violation、MISSED_RELOC 或 OOT3D FATAL。正式 runtime 构建退出 0，见 check17/runtime-build.log。未更新 Downloads。真机继续停测，后续需独立定位线程启动后至首次交换间的故障，不能将模拟器结果当成真机修复证据。
- 用户要求继续打包复现，已交付 Downloads/OoTCheck18.sisx（0.18.0，沿用检查 UID，SHA-256 49241f4a42797fd01415b5b39b41355ed9ab9419dfe0520bda2dbb46a7d570ed）。沿用 17 的等待引用与黑屏优化，去除 500 ms 截图延迟，增加 clear_end、pad_begin/end、swap_begin，逐条 Flush。RM-807 同一安装包连续启动三次，$PHONE/check18/run{1,2,3}.txt 都通过首次交换并在首次 PICA Draw 请求时 PASS 退出。首轮 list_submit 2 在交换后，另两轮在交换期间。emulator.log 未见 panic、access violation、MISSED_RELOC、OOT3D FATAL。签名和三项兼容声明已复验。待真机单次 E:\ootcheck18.txt，仍有整机关机风险，未替换正式包。
- 真机 Check18 仍偶发关机。异常 120 行 1681 字节是正常 147 行 2058 字节的精确前缀，尾行为 first_svc_thread 8、first_svc_number 34（0x22）。日志在 Dispatch 开头记录，不能确认已执行仲裁。正常多出 DSP 19、GSP 8、HID、清屏、按键、交换和 PASS。用户报告 11、18 成功退出后仍黑屏但可点击桌面。见 D31。
- Check19 无窗口，不初始化 EGL，不绘制或交换，保留软件传输和首次 PICA Draw 入口。RM-807 模拟器 $PHONE/check19/run{1,2,3}.txt 均 arb8_type 1、arb8_range_ok 0、arb8_word -1、arb8_sleep 0、headless_present 0、PASS 0。类型 1 不写回该字，真机类型待核。Downloads/OoTCheck19.sisx SHA-256 c13108091f27d47a3ef5ea32eb33f8b461068097e9628b14a2625dad0cf07733。
- Check20 恢复窗口，在首次绘制请求处退出命令解析，GPU 线程 glFinish 并依次释放 context 和 window 后才结束进程。$PHONE/check20/run{1,2,3}.txt 均 finish_done 0、context_released 0、window_released 0、PASS 0。19 和 20 的 emulator.log 均未见 panic、access violation、MISSED_RELOC、OOT3D FATAL，签名和三项兼容声明已复验。Downloads/OoTCheck20.sisx SHA-256 b844621d3cb76bfc999b4af9ce573df2e528844ce84fc0cabcf9996b751f20e6。先 19 后 20，若关机先取日志，不反复复现。
- 真机 Check19 仍关机，119 行、1698 字节，尾部 arb8_type 1、arb8_address 519825416、arb8_range_ok 0、arb8_word -1、arb8_sleep 0，基址 514850816。无需窗口和 EGL 就可发生。没有证据确认系统内存写坏。Check20 暂不测。
- 本地 check21 改用每线程独立信号量，保留无窗口和 DSP、HID。RM-807 三次 PASS，首个 arb8_type 均为 0，首次等待后 run1/2 是 DSP IRQ 首先发信号，run3 是 VBlank，三次均 sem8_back 0。启动时序已有变化，不能归因条件变量。未交付 21，按用户要求优先排查系统记录。见 D32。
- Check22（Boot report）覆盖检查包，仅读开机原因、故障信息和已导出文件元数据，追加到 E:\ootcheck22.txt。Downloads/OoTCheck22.sisx SHA-256 ebd8263379c3e50580e57d8207658eb87bb5e8717fdc44a5dd5698ec6d133b06，签名及三项兼容声明复验通过。$PHONE/check22/project 为源码，run1/2.txt 验证新建和追加，emulator.log 明确 HAL 2/3/4 未实现，status=-1；模拟器不能验证真机故障记录。待 808 当前开机报告。
- 真机 Check22 各 HAL 调用 status=0，startup_raw=1 (ColdReset)、hal_startup=0、fault_reason=-1、exception_id 和 hal_exception 均 -4097。三个 C 盘根目录导出文件 status=-1，未发现。不能把异常编号当作本次 panic 原因。查本地 RM-807 ROM 文件名有 mobilecrashstarter.exe、mobilecrashdriver.ldd、applicationcrashsourceplugin.dll，无法确认是否启用内核记录。公开 [EIKSRVUI.CPP](https://github.com/SymbianSource/oss.FCL.sf.mw.classicui/blob/master/uifw/EikStd/srvuisrc/EIKSRVUI.CPP#L1415-L1422) 的 C:\resource\ErrRd 仅追加弹窗类别和原因，不写日志。可先检查 E:\ 和 C:\Data 已导出的同期记录，不需复现关机。
- Check23（Crash report）沿用检查包 UID，只读查询 HAL、ErrRd、MobileCrash 三个 ROM 文件及进程名，检查 [S60 测试工具配置](https://my.diffend.io/gems/testability-driver/0.9.2/1.0.0/page/18) 中的 C:\、C:\Data、E:\、F:\ 和部分 Data、Logs 目录，非递归匹配 *crash*，每目录最多记录 32 项分类、大小和时间，不记录文件内容或具体文件名。没有找到 Belle FP2 零售版启用开关的可靠说明。进程快照和文件存在性不能证明内核记录已启用。
- Downloads/OoTCheck23.sisx SHA-256 991219ff5c3f9ad0a94e0b30bb5c881bda5d6decfd112b39c58fb7f72e8cc755。签名、三项兼容声明通过。$PHONE/check23/project 源码，run1.txt 空目录、run2.txt 准确检测模拟器 E 盘临时 7 字节样本，样本已移出。两次均 report_end，emulator.log 无 panic、access violation、MISSED_RELOC。模拟器 Z:\sys\bin 查询 -46 是拒绝访问，不代表不存在。待真机 E:\ootcheck23.txt，无需重启或触发关机。
- 真机 Files.zip 六份 MobileCrash 报告均通过 ZIP CRC，文件名日期 12 月 6、7、8、9、10、12 日。每份可读的唯一 EXE 名均为 phoneui.exe，含 Z:\sys\bin\phoneui.exe 和 Exception，从进程名开始的 82 字节一致。未匹配 ootcheck、oot3d 或两个应用 UID 的小端字节。该类异常在本轮测试前已出现，不能据此归因整机关机。包中无 ootcheck23.txt。文件名包含设备标识，不记录原名，未上传或入库。
- Check24（D33）证据在 $PHONE/check24，diagnostic.patch 相对 19，verify.py 对实际 Ready 函数的 4088 种组合检查通过。sim/ 同一 SISX 的模式 0/1/2 各 3 轮，顺序 01、11、21、22、12、02、13、03、23。全部到达 first_draw_request 并 PASS。每轮首个等待期间广播源为 DSP IRQ，选中线程 8 的是线程 7。非超时返回时仍未就绪的次数（全体 / 线程 8）分别为条件变量广播 1789–1810 / 159–162、独立信号量群发 2149–2218 / 31–33、独立信号量定向 0 / 0。各轮事件总数有差异，详见 summary.txt。未复现断电。
- Downloads/OoTCheck24.sisx（固定模式 2）SHA-256 ff64baa20ecd01fc9f114bc9c6462142041ba7b1f2acc53ef9e5a004e9ee1b4f，签名、三项兼容声明和文件比对通过。独立 run1–3.txt 均 arb8_type 1、arb8_word -1、event8_ready 0、wait8_back_ready 1、arb8_done 0、PASS 0。两个 emulator.log 均无 panic、access violation、MISSED_RELOC、OOT3D FATAL。模拟器已恢复固定包。正式游戏未动。待 808 单次 E:\ootcheck24.txt，若关机不重复启动。
- 真机 Check24 日志 518 行，PASS 0。arb8_type 1、地址 519825416、值 -1，与 19 一致。首次等候时 DSP IRQ（959）先拿锁，event8_ready 0；线程 7 随后选中 8，wait8_back_ready 1、arb8_done 0。共 606 次非超时等待返回，线程 8 占 354 次，两组未就绪返回均为 0。第 508 行已到 first_draw_request，第 509 行线程 7 又选中线程 8，汇总时 355 次选中与 354 次返回不构成丢失唤醒证据。探针停在实际绘制之前。
- Check25 见 D34，$PHONE/check25/diagnostic.patch 相对 24。模拟器 run1–3.txt 均首次仲裁完成、first_sender8 7、selected8_by7 24/22/23、selected8_other 0、未就绪返回均 0、PASS 0。emulator.log 未见 panic、access violation、MISSED_RELOC 或 OOT3D FATAL。Downloads/OoTCheck25.sisx SHA-256 4d06b3b50368c1fd50dd63584219220121f554defb659764ce0c9bede463b2c3，签名及三项兼容声明通过，未改正式包。待真机 E:\ootcheck25.txt。
- 真机 Check25 169 行、2486 字节，PASS 0。线程 8 与 19、24 一样等待地址 519825416、类型 1、值 -1；首次事件来自 DSP IRQ（1026），event8_ready 0，随后 first_sender8 7、wait8_back_ready 1、arb8_done 0。线程 7 选中 8 共 152 次，8 返回 152 次；全体返回 545 次，未就绪返回均为 0。首次等待 3 ticks，从设置等待到首次绘制请求汇总 86 ticks。去掉逐次选中刷盘后仍越过前次停机区间，不能由两次无窗口成功确认已解决偶发关机。
- Check26 保持 25 的 HLE 不变，恢复 20 版窗口、按键和 EGL 清理，调用 12 版的逐阶段 GL 检查，首次实际 Draw 返回后退出命令解析，glFinish 并释放上下文和窗口。$PHONE/check26/verify.py 验证 RM-807 三轮 run1–3.txt 首次仲裁完成、未就绪返回 0、present_end 0、draw_returned 0、finish_done 0、context_released 0、window_released 0、PASS 0。emulator.log 未见 panic、access violation、MISSED_RELOC 或 OOT3D FATAL。Downloads/OoTCheck26.sisx SHA-256 34f0ad88c569e6639bfc0a418744cf4b730577e0d14305657061c98ecd4fad88，签名和三项兼容声明复验通过。待真机单次 E:\ootcheck26.txt，仍未替换正式游戏。
- 真机 Check26 为 209 行 3094 字节，check26/verify.py 对真机记录检查通过。depth16，首次等待地址相对基址仍为 +0x4be808。线程 7 选中 8 共 163 次，8 返回 163 次；全体 587 次，未就绪返回均为 0。首次绘制前 present_end 0，随后 link_done、uniform_constant、draw_returned、finish_done、context_released、window_released 均为 0，PASS 0。
- Downloads/OoTCheck27.sisx SHA-256 87c2eb6210efb5fd74be358dcf0e1c81cee6f25e25b3b990747a2b61cdaf8be4。$PHONE/check27/verify.py 校验模拟器三轮均按 4、13、18 次累计绘制记录 top_swap 1–3，随后 glFinish、资源释放与 PASS。未见 panic、access violation、MISSED_RELOC、OOT3D FATAL。待真机 E:\ootcheck27.txt。
- 0.4.2 完整包见 D35。scripts/phone_build.sh 生成 $PHONE/full042/OoT3D-0.4.2.sisx，Downloads 同名成品 SHA-256 fd8651ca66f7db4cd7a0ee0b88b58ef471dbdf622643dcbebf1c68e76c610242，两个包签名及兼容声明已复核。pytest -q tests 52 passed。Downloads/oot3d.zip 四个文件哈希与模拟器现有数据一致。RM-807 dynarmic 覆盖安装启动见 full042/emulator.log、progress3.png、finalview.png。已进入标题动画、虚拟按键可见、音频设备 32 kHz 双声道初始化，未见 panic、access violation、MISSED_RELOC 或 OOT3D FATAL。模拟器 Track 有结构大小警告，未试听、未验证真机稳定性，未重跑三基址全流程。两槽和 system.dat 哈希与 save-before 一致。

### 2026-12-12 Check27 重跑、Check28 和 0.4.3

- $PHONE/check27/phone-retest.txt 与上次均在 list_begin 4 后 draw_returned 1285、FATAL，无 top_swap。重跑未就绪返回 0。见 D36。
- $PHONE/check28/verify.py 验证 RM-807 三轮 run1–3.txt 全部 PASS，均命中 startup_cpu_vs，累计绘制 4、13、18 次时上屏，首次 swap_ticks 为 463、471、446。完成 glFinish 和资源释放。待 808 前台单次 E:\ootcheck28.txt。
- $PHONE/full043/bench.py 在 RM-807 dynarmic 各跑一次，启动请求起每约 0.5 秒采样。base.log 对 new.log 控件 10.96→5.05 秒、加载图案 12.57→11.44 秒、开场 43.13→41.90 秒。base/13.png 与 new/11.png 逐字节相同。未控制主机负载，非真机耗时。emulator.log 仅确认请求音量 2/10（后来被 SDK 覆盖，见 D38）、音频 32 kHz 双声道。两包日志未见 panic、access violation、MISSED_RELOC 或 OOT3D FATAL。两槽及 system.dat 哈希不变。pytest -q tests 52 passed。未验真机、未重跑三基址全流程。
- Downloads 两包签名及三项设备声明复验通过。OoTCheck28.sisx SHA-256 7a91e44b8b4e908258d06219f07683140f69a75d4584aa71f5cd014dfb0120ca，OoT3D-0.4.3.sisx SHA-256 b95dcd6b5f7ed0f291aab0166553f4dd58bc43a97250530caee0310a07dda719。

### 2026-12-12 Check30 和 0.4.4

- 见 D37。$PHONE/check29 和 check30 的 verify.py 各验证三轮模拟器 PASS，top_swap 1–3 分别在累计 4、13、18 次绘制后。29 仅内部对照。30 为原始 GPU 路径、8 MiB 堆，待 808 前台一次 E:\ootcheck30.txt。
- $PHONE/full044-8m/tests.log 53 passed，RM-807 dynarmic 完整包见 new.log、scene.png、emulator.log，第二个 GPU 程序键 650f3857a005397d。两份 Downloads 文件的签名和三项声明复验通过，逐字节确认包内为校验过的 8 MiB 上限 EXE。OoTCheck30.sisx SHA-256 10646e7bedf2d49245939c4ae8b85fbe296d0fb1e6046fd34ae241ad0f5503f1，OoT3D-0.4.4.sisx SHA-256 275812800dfd4a0dd5a4f71ed918dec31699f8e32a3a11700a0d3e0ca33ea429。未验证真机，未重跑三基址。

### 2026-12-12 0.4.5 启动音量修复

- 见 D38。$PHONE/full045/tests.log 53 passed。Downloads/OoT3D-0.4.5.sisx SHA-256 708c403bdeef3300a6d9b2af97c21292fca33a37dc621f338bcba9e41c047a48，签名和三项兼容声明复验通过，内嵌 EXE 堆上下限 4096、8388608 字节。
- RM-807 dynarmic 覆盖安装，full045/emulator.log 在启动和首次填充时均记录 request=2 actual=2 max=10，0xa3 按两次后读到 1、0，0xa2 恢复。vol-0xa3-8866.png、vol-0xa2-8866.png 显示静音和两格。未做真机听验，未人为触发欠载，Check30 仍待真机反馈。

### 2026-12-12 Check30 真机复现、Check31 和 0.4.6

- $PHONE/check30/phone.txt 为 219 行 3231 字节。585 次等待返回中未就绪 0，第一次 draw_returned 0。最后 12 行与 check27/phone-retest.txt 相同，列表 4 第二次链接完成，c 96 后 draw_returned 1285、FATAL，未到 top_swap。日志无法判断是否整机关机。
- $PHONE/check31/verify.py 校验三轮模拟器 PASS，上屏时累计绘制 4、13、18 次。第二次绘制 startup_key 1，4 顶点、最大索引 3、96 槽。堆读数见 D39。待真机 E:\ootcheck31.txt。
- $PHONE/full046/tests.log 54 passed。两个 Downloads 包已复验签名、兼容声明、内嵌 E32 堆字段以及安装后 EXE 一致性。OoTCheck31.sisx SHA-256 2f3318a7ad6a1a89faf7bc23c93d25f9d9a149efb98bf41c743eb066ca9006b4，OoT3D-0.4.6.sisx SHA-256 4746f83dff595fa0fb87fccae6ee0122e575d756fbe195971c175338f0d52629。
- RM-807 dynarmic 0.4.6 已出现加载图案及开场画面，见 full046/load.png、intro.png、opening.png。两包启动日志未见 panic、access violation、MISSED_RELOC 或 OOT3D FATAL。尚未验证 808 稳定性。

### 2026-12-12 Check31 真机第二次绘制失败

- $PHONE/check31/phone.txt 共 256 行 3837 字节。626 次等待返回中未就绪 0。draw_index 0 和 1 均为 4 顶点，最大索引 3，索引宽 2 字节，active_slots 96。heap_max 142606336、heap_size 7408、heap_free 和 heap_largest 4492，前后相同。
- 第一次绘制成功。列表 4 的第二次绘制 startup_key 1、vs_bytes 18761，链接、常量、纹理、固定状态、elements_ready 均为 0。第 254 行 draw_returned 1285，随后 FATAL，再次打印同一错误，未到 top_swap。无法由此确认整机关机原因。
- Check32 见 D40。$PHONE/check32/verify.py 验证模拟器三轮 PASS，前两程序 vs_slots 为 96、29。三次交换分别在累计 4、13、18 次绘制时完成，未见 panic、access violation、MISSED_RELOC 或 OOT3D FATAL。模拟器安装后 EXE 与打包输入相同。Downloads/OoTCheck32.sisx SHA-256 c203c3e2908bb2ed5192230ce17643f5070e94c5cdae0f358beb5deef5c29334，签名与兼容声明复验通过。待真机 E:\ootcheck32.txt。

### 2026-12-13 Check32 真机与 Check33

- $PHONE/check32/phone.txt 258 行 3863 字节。第二次绘制 startup_key 1、vs_slots 29、vs_bytes 18660、active_slots 29。elements_ready 0 之后仍报 draw_returned 1285，未到 top_swap。见 D41。
- Downloads/OoTCheck33.sisx SHA-256 4b140a740aa43ee308ae1b2a8e9416b9bb92db6ea8d935dfcb90ad5400b23fe9，签名及三项兼容声明复核通过，模拟器安装 EXE 与打包输入相同。$PHONE/check33/verify.py 验证 RM-807 三轮控制绘制、原绘制及三次交换均 PASS。第二次绘制使用 64×64 RGBA4，解码后 RGBA8 上传 16 KiB。glslangValidator -l 校验短顶点程序与导出的片元程序通过。待 808 的 E:\ootcheck33.txt；完整包未改。

### 2026-12-13 Check33 真机对照与启动顶点程序拆分

- $PHONE/check33/phone.txt 287 行 4345 字节。Broadcom VideoCore IV HW、GLES 2.0、GLSL ES 1.00，顶点和片元 uniform 各 128 向量、varying 8、纹理尺寸 2048、纹理单元与顶点属性各 8。第二次绘制 64×64 格式 4，prior_finish、control_draw、control_finish、original_ready 均 0，随后 draw_returned 1285。见 D42。
- Downloads/OoTCheck34.sisx SHA-256 fec038d3a65510e57f6f85b4c80ef44e18c9c60d1cf4cd669397b9b187a0d2b8。$PHONE/check34/verify.py 三轮模拟器 PASS，vs_branch 2、vs_bytes 4078、vs_ifs 6、vs_slots 20、specialized_finish 0，三次上屏分别为 4、13、18 次绘制。待真机 E:\ootcheck34.txt。
- Downloads/OoT3D-0.4.7.sisx SHA-256 a4644468a98a5128b4b2ac3bad0cc2d1832137d92d15efe7d1d96f19fdf48f82。两包均验签、兼容性声明和安装后 EXE 一致。$PHONE/full047/tests.log 54 passed，含三个分支与动态路径测试。RM-807 dynarmic 完整包生成 6ebb997ab444185e.vert 4078 字节，tools/validate_shaders.py 42/42 通过。new/4.png 与 new/11.png 分别与 full043 同序号截图逐字节相同。两包日志未见 panic、access violation、MISSED_RELOC 或 OOT3D FATAL。配置已还原，存档哈希未变。后续仍有其他较长程序，未验证 808 运行或重跑三基址。
- 808 真机 Check34 的 $PHONE/check34/phone/run1.txt 共 393 行 5973 字节，进入 phone 目录运行 python3 ../verify.py 通过。第二次绘制 vs_branch 2、vs_slots 20、vs_bytes 4078、vs_ifs 6，draw_returned 0、specialized_finish 0。累计绘制 4、13、18 次时 top_swap 1–3，finish_done、context_released、window_released、PASS 均为 0。确认此次原 GL 1285 位置通过，未证明具体驱动资源瓶颈或偶发关机已解决。Downloads 的 0.4.7 与原构建逐字节一致，待真机完整包。

### 2026-12-13 0.4.7 真机加载后闪退，扩展开场程序优化

- 用户报告未到标题，见 D43。$PHONE/full048/tests.log 54 passed，tools/validate_shaders.py 检查 54/54 通过。RM-807 dynarmic 模拟器进入月夜开场，出现 32000 Hz 双声道、DevSound 回读 2/10。序号 3 的顶点源码从 18056 字节、44 处分支降到 3918 字节、6 处分支。new/4.png、new/13.png 分别与 full047 的 new/4.png、new/12.png 逐字节相同。配置已恢复、两个存档和 system.dat 哈希不变。未验证 808，未重跑三基址。
- Downloads/OoT3D-0.4.8.sisx SHA-256 eddea8d6cfc47eeaaeb124d8d0a4cb8155ffae197c9e738d9356a9f19f9bb800，签名和三项设备声明通过，安装后 EXE 与打包输入一致。$PHONE/check35/short45 内部测试完成 1737 次绘制和 45 次上屏，21 个程序首次同步成功。
- Downloads/OoTCheck35.sisx SHA-256 3a30b025af201a2fe6076560d95956fac57173f0e9f0460b9197b9ba9edb305e，签名、三项声明及安装后 EXE 一致性通过。$PHONE/check35/verify.py run1.txt 通过，27 个程序、6310 次绘制、120 次上屏，audio_first_volume 2，完成释放并 PASS。两包模拟器日志未见 panic、access violation、MISSED_RELOC、OOT3D FATAL。待 E:\ootcheck35.txt。

### 2026-12-13 808 链接失败与 GPU Batch 1

- $PHONE 为 ~/Developer/oot3d-local/m4-phone-1212。check35/phone.txt 9755 字节，19 次 top_swap，0–12 完成，13 顶点和片元编译完成后 link_begin、FATAL、link generated program 0。未记录驱动原因。audio_configured 32000、audio_first_volume 2000，缺少最大值。D44 记录资源限制与应对措施。
- Downloads/OoT3D-0.4.9.sisx SHA-256 7fb364ed19f210238f29db123864152a488f2776e54f934ba7eb7b5e2a597f1b，Downloads/OoTCheck36.sisx a83d0b202286c1597c84a6e969e386be365eb417ee73c1f2f4938d337032a05c，cmp、phone_sis.py --verify-only 签名及三项声明通过。RM-807 模拟器 full049/shaders 60/60 GLSL 校验通过，scene.png、late.png 到月夜开场，音量 2/10，存档未变，配置恢复。check36/run1.txt 29 个程序、6310 次绘制、120 次上屏、音量 2/10、释放后 PASS 0。新增编译与链接 info log。
- $PHONE/batch1/GPU-Batch.sisx SHA-256 ab832dcf97f3ba731c9efa83a78340534d7d64954e631af6298ab8ce4656ec0f，复用 OoTGPU UID 0xe56eba09。私有 project 在 gpucheck 基础上定义 OOT_GPU_BATCH=1，用 tools/shader_corpus.py 依次读取 full049、full048、full047 的 shaders 及 handset-read、icon、proberun、volume、zfixed 的 -shaders 目录生成 cases.h 和 manifest.json。含派生数据，禁止外发。v1、v2 合成绘制实验在完成批次后模拟器崩溃，v2 最后记录 begin batch_swap。交付版取消合成绘制，sim.txt 178/178 链接、交换、finish、PASS 0，模拟器正常退出。case 27 新、34 旧，138 需区分首次绘制失败。result 0/1/2/3 对应链接成功、顶点编译失败、片元编译失败、链接失败。
- pytest -q tests 56 passed。tools/shader_preflight.py "$PHONE/batch1/project/manifest.json" "$PHONE/batch1/sim.txt" "$PHONE/full049/shaders" --simulator 当前 30 对均已覆盖，属性、varying、VS/FS uniform、片元采样器声明峰值 8/5/97/16/4。收回真机 E:\ootbatch.txt 后替换 sim.txt 并去掉 --simulator。待真机及三基址回归，M4 未验收。

### 2026-12-13 真机 GPU Batch 1 和 Check36 回收

- Downloads 安装包 SHA-256 与 batch1 相符，日志归档 $PHONE/{batch1,check36}/phone.txt。VideoCore IV HW 完成 178 对，161 成功、17 链接失败，全部 CUSTOM-8 Too many texture accesses / Caused by uniform array access。vs_textures 0、combined_textures 8、renderbuffer 和 cube_size 2048。
- 动态 uniform 下标源码计数 0、12 分别通过 150、11 对，18、24、48 分别失败 3、4、10 对。未测 13–17，不能断言精确硬件阈值。当前 30 对中 case 9、10、22 失败，旧 case 34 失败，新 case 27 成功。tools/shader_preflight.py 对超过 12 的新组合提前提示风险，pytest -q tests/test_shader_corpus.py 3 passed。
- Check36 真机 19 次 top_swap，程序 13 finished_program，14 键 5433c9eb2daf5173 与 case 9 同报第 100 行 CUSTOM-8。audio_first_volume 2000 / audio_max_volume 10000。三组失败源码中每个骨骼的地址 x/y 来自相同标量，位置和法线各读三行，下一步在能证明地址相等时显式复用三行，将 18 次降到 9 次并重测。未判定旧整机关机原因。

### 2026-12-13 GPU Limits 0.3.0

- $PHONE/limits1/GPU-Limits.sisx SHA-256 b7e3665728709b9b60b737146944ce86e74addcada9cef8e2455666d03baa74c，UID 0xe56eba09，升级 GPU Batch，含私有派生样本，仅保留私有目录。签名和三项设备声明验证通过。生成命令 tools/gpu_limits.py "$PHONE/limits1/project" --generate "$PHONE/full049/shaders"（复现请换新输出目录）。私有工程用 symbian app build，phone_heap.py 调整到 128 MiB，symbian package 后 phone_sis.py 使用该 UID 签名。
- limits_id 941559。tools/validate_shaders.py 校验 800/800。RM-807 模拟器安装后 EXE cmp 一致，limits1/sim.txt 完成 400 对、0 拒绝、PASS 0，退出正常，emulator.log 未见 panic、access violation、MISSED_RELOC。前六例动态访问 18/9、18/9、18/9。模拟器未复现真机 CUSTOM-8。
- 待 808 E:\ootlimits.txt，执行 tools/gpu_limits.py "$PHONE/limits1/project" --report ~/Downloads/ootlimits.txt。阶段 1/2/3 分别为顶点编译、片元编译、链接。容量组数字为数组长度，真实组数字为动态访问次数。详见 D45。
- pytest -q tests 59 passed，见 limits1/tests.log。

### 2026-12-13 808 GPU Limits 回收，0.4.10 与 Check37

- limits1/phone.txt 清单 941559，317/400 链接成功，83 次 CUSTOM-8，原版 1/3/5 全拒，复用版 2/4/6 全过，见 D46。tools/shader_preflight.py 加 --limits "$PHONE/limits1/project/manifest.json" "$PHONE/limits1/phone.txt" 合并已测哈希。
- full0410/long/shaders 58/58 通过，三个 18→9 的程序与 2/4/6 顶点和片元逐字节相同。29 对中另有三对 12→6 的新源码未经真机测试。RM-807 full0410/late.png 和 long/late.png，配置恢复，save00、save01、system.dat 哈希未变。pytest -q tests 59 passed，更新预检后两个相关测试文件 5 passed。
- check37/verify.py 校验 run1.txt 29 程序，6310 绘制，120 次上屏，释放并 PASS。两包安装 EXE cmp 通过，日志未见 panic、access violation、MISSED_RELOC、OOT3D FATAL。Downloads/OoTCheck37.sisx SHA-256 26a2c918393a73acefe86775c4428680731c9f8550ddbfc53698e1be2e461e2b，OoT3D-0.4.10.sisx 67213cd959655b361ea02852ca55eac78257a27338e448ccafb79af3d38e35ad，三项兼容声明通过。待真机 E:\ootcheck37.txt 及完整包。未重跑三基址。

### 2026-12-13 Check37 真机首绘异常，0.4.11 Check38 选档回归

- $PHONE/check37/phone.txt 19 次 top_swap，程序 13 link_done 0，failed_draw 164，draw_returned 1285，早于选档。完整包卡死暂无对应手机日志。D47 记录区别和处理。
- $PHONE/check38/baseline 复用 0.4.10 渲染逻辑，RM-807 选档进入树屋，53 程序里 44 有 24 次动态读取，顶点 SHA-256 97d56d8a80ac4009c08cdab3c7b5dc85a84b74542120393c0fdef0fdb5723376。修复后 check38/run1.txt 使用同一档进入树屋（slots.png、house.png），56 程序，动态读取峰值 12，程序 13 源码与 full049 对应文件 cmp 一致，14 与 GPU Limits 例 2 一致。末次采样 665 次换帧，29339 次绘制，85/85 RomFS 完成，3 次存档读取完成，记录到的 GL 错误为 0。模拟器未复现卡死。配置和存档哈希不变，日志未见 panic、access violation、MISSED_RELOC、OOT3D FATAL。112/112 GLSL 校验，pytest -q tests 59 passed。
- Downloads/OoT3D-0.4.11-Check38.sisx SHA-256 7513528d72b4f51606f85c47389fa2a88fdd74066cf3c5a380492099cc907980。签名、三项声明、128 MiB 堆、安装后 EXE 一致性通过。覆盖完整版，无需卸载。待真机 E:\ootcheck38.txt，未重跑三基址。

### 2026-12-13 开场性能、关闭事件和预编译能力

- 见 [BCM2763 实测](bcm2763.md) 与 D48。Check38 真机日志尚未收到。模拟器 check38/run1.txt 第 6、7 次采样均 19 帧，期间程序号 14→22，RomFS 60/60 未变。前 23 对仅 11 份唯一顶点、15 份唯一片元，旧路径 46 次编译和至少 46 次同步日志刷新。无法据模拟器认定真机瓶颈。
- Downloads/OoTCheck39.sisx SHA-256 4dadbd437cd22effd191d6c03a3e90d675c829590ee7892f1800537b9535bd77，独立 UID 0xe56eba08。$PHONE/check39/bench.patch 基于 0.4.12。RM-807 run1.txt 57.69 秒采样，484 次换帧，37 个程序，40 次编译，累计命令 9.88 秒（含程序创建 2.09 秒），Swap 27.86 秒，最长 1.00 秒；触屏退出 touch.txt 与 60 秒自动退出分别验证。未验证 808，待 E:\ootcheck39.txt。
- Downloads/OoT3D-0.4.12.sisx SHA-256 c6575a4670bee54914b02415a736006bd5dd393f1e35d45dbc9359a4ad5691ce。无诊断日志与超时。full0412/slots.png、house.png 已查看，读档进入树屋，三个存档文件哈希不变。pytest -q tests 59 passed，见 check39/tests.log。
- Downloads/GPU-Binary.sisx SHA-256 c279a458630500746d465674e509ca177ca6899a6840ee30487f7b66b141be4c，独立于游戏，复用 GPU Batch UID。binary1/project 基于 gpucheck 加 OOT_GPU_BINARY=1 和 Symbian::EGL，版本 0.4.0。binary1/sim.txt POWERVR EKA2L1 shader_formats 0、oes_get_program_binary 0、PASS 0。三包签名、兼容声明和安装后 EXE cmp 通过，模拟器日志未见 panic、access violation、MISSED_RELOC、OOT3D FATAL。M4 尚未验收。

### 2026-12-13 Check39 真机连续报错及系统冻结

- 用户反馈完整版 0.4.12 点 Start 后系统冻结、声音仍播、无法切换任务，需要拔电池。未收到完整包冻结现场日志，避免重复测试。$PHONE/binary1/phone.txt shader_formats 0、oes_get_program_binary 0。
- check39/phone.txt 14 条采样，15.064125–42.220375 秒内 25→97 帧，3→75 次 GL 错误，首错 1285，23 个程序未新增；跨度 27.15625 秒，命令 5.72025 秒，合成 0.008 秒，交换 0.09925 秒，剩余 21.32875 秒含错误查询、调度与等待。10 个采样均 phase 5。未证明系统调用饱和或驱动死锁。D49 解释计时口径。
- Downloads/OoTCheck40.sisx SHA-256 ab7786d8a1860873dfae80f4047ea612475349d2edf818eedf4d6b92d64b5ef7。独立 UID 0xe56eba08，25 秒线程超时或 65 帧，触屏、失焦退出，系统冻结时不保证生效。check40/bench.patch 已 git apply --check。签名、设备声明、EXE cmp 通过。RM-807 run1.txt 21.35 秒到 65 帧自动退出，2882 Draw，241 次查询无错误，未见 panic、access violation、MISSED_RELOC、OOT3D FATAL。未在手机运行。runtime-build.log 工作树构建通过，未替换已发布完整包。

### 2026-12-13 更新 Mac 交接

- 已将 0.4.12 真机冻结风险、工作树保护与已发包差异、Check39 计时盲区及 Check40 采样解读写入 [交接文档](handoff-mac.md)。复核 Downloads 中 Check40 的 SHA-256 与上条一致，私有 bench.patch 的 git apply --check 通过。尚无 Check40 真机日志，本次未重新运行游戏。

### 2026-12-13 Check40 真机回收与 GPU Draw 0.5.0

- 真机 `~/Downloads/ootcheck40.txt` 归档至 `$PHONE/check40/phone.txt`（2094 字节、14 行，SHA-256 `c92ff810758ebee98fd0e0b2a7617c17d539aa85fd4f7beed81d34c549bee28a`）。于 12.782250 秒、21 帧、174 Draw、15 个程序停在 `current=14`（`5433c9eb2daf5173`）`phase=12`、`err=1285`。0–13 号全部通过首次绘制；`sampledLockUs=0`（37,865 次加锁）、`svc=22353`、`gpuThreadCpuUs=217010`（`cpuStatus=0`，至 11.25 秒）、`maxSwapUs=1000`、`maxQueryUs=86125`。见 D50。
- `runtime/` 未改动。新增 `gpucheck/draw.inc`、`tools/gpu_draw.py` 和 `tests/test_gpu_draw.py`，`pytest -q tests` 63 项全部通过。
- 生成 `$PHONE/draw1/project`（32 组，`draw_id 54880603`），`tools/validate_shaders.py` 64/64 通过 GLSL ES 1.00 严格校验，`glslangValidator -l` 32/32 对链接通过。按 128 MiB 堆构建打包 `Downloads/GPU-Draw.sisx`（945116 字节，SHA-256 `ff59090c81978a50d8cc30fa72be0aab440e8eacd7cb79193bfd04c951845ec9`，UID `0xe56eba09`，版本 `0.5.0`），签名与三项设备声明复验通过。
- RM-807 EKA2L1 模拟器安装并运行，安装后 `ootgpu.exe`（SHA-256 `7aefd453d81727348d136fefc0d1bc0e9697309aed649a3c7cb7b42f835a3b41`）`cmp` 一致；`tools/gpu_draw.py "$PHONE/draw1/project" --report "$PHONE/draw1/sim.txt" --simulator` 32/32 `result 0`、`gl_err 0`、`draw_swap 0`、`draw_finish 0`、`PASS 0`，`draw1/emulator.log` 无 panic、access violation、MISSED_RELOC 或 FATAL。待 808 单次 `E:\ootdraw.txt`，回收后执行 `tools/gpu_draw.py "$PHONE/draw1/project" --report ~/Downloads/ootdraw.txt`。

### 2026-12-13 draw1 真机回收与 GPU Draw 2（0.6.0）

- 真机 `~/Downloads/ootdraw.txt` 归档至 `$PHONE/draw1/phone.txt`（2774 字节、213 行，SHA-256 `cdd5174fec5e773c511c5a3e6b5957285d7e195d3afa09eaf8bdb3d2756cf46c`），`VideoCore IV HW`、`draw_id 54880603`、`PASS 0`。32 例中 17 例通过（8 个合成对照 + `p13_orig`、`p15_orig`、`p42_orig`、`p45_orig`、`p45_clean`、`p07_orig`、`p19_orig`、`p31_orig`、`p47_orig`），15 例在 `glDrawElements` 后报 `1285`（全部 15 个骨骼行复用变体，含仅 5108 字节/6 次读取的 `p13_clean`）；15 次上下文重建 `reset_status 0` 均成功。见 D51。
- 扩充 `gpucheck/draw.inc`（支持 `cb`/`cs`/`cn` 分组 uniform 与 `GL_FLOAT_VEC3` 截断）、`tools/gpu_draw.py`（`--suite draw2` 共 26 组）及 `tests/test_gpu_draw.py`，`runtime/` 与 `$PHONE/draw1/` 保持未改。`pytest -q tests` 64 项通过。
- 生成 `$PHONE/draw2/project`（26 组，`draw_id 150050515`），`validate_shaders.py` 52/52 通过 ES 1.00 校验，`glslangValidator -l` 26/26 链接通过。构建并按 128 MiB 堆调整打包 `Downloads/GPU-Draw2.sisx`（900552 字节，SHA-256 `f327758d21edf2d3516c94f7f4d3f9e62dbb1d1b083da6bf2ed4dfe8a3023e94`，UID `0xe56eba09`，版本 `0.6.0`），签名与三项设备声明复验通过。
- RM-807 EKA2L1 模拟器安装并运行 `0xE56EBA09`，`ootgpu.exe`（SHA-256 `604ff12eb2a88efb702fe78582337ce243afaba1401aecf5900b9b01dc7e5772`）`cmp` 一致，`draw2/sim.txt` 26/26 `result 0`、`gl_err 0`、`PASS 0`，`draw2/emulator.log` 无 panic、access violation、`MISSED_RELOC` 或 FATAL。待 808 单次运行 `GPU-Draw2.sisx` 并收回 `E:\ootdraw.txt`，执行 `tools/gpu_draw.py "$PHONE/draw2/project" --report ~/Downloads/ootdraw2.txt`（或对应路径）。

### 2026-12-13 draw2 真机回收与 0.4.13 分拆蒙皮修复

- 真机 `~/Downloads/ootdraw (1).txt` 归档至 `$PHONE/draw2/phone.txt`（SHA-256 `398a0c19150bc84fb81979054c54fbfce39363e109c0ae8a27e8cde79e7c58fd`，`VideoCore IV HW 7937`，`draw_id 150050515`，`PASS 0`）。12/26 通过（`b01`–`b05`、`b11`–`b15`、`s06_p14_vec3_norm` link 51 ms / draw 154.6 ms、`s11_p14_15inline_ctrl`），14/26 失败（`b06`–`b10`、`s01`–`s05`、`s08` 报 `draw 1285` 并全部 `reset_status 0` 恢复；`s07`/`s09`/`s10` 报 `link CUSTOM-8`，72 标量读）。见 D52。
- 全盘检索 `romfs/CmbVShader.shbin` 与全量 1,998 个 CMB（12,165 SEPD、12,679 PRMS）：仅 `CmbVShader` 使用相对寻址（`uMatrixPallet` `c20..c49`，全游戏最大骨骼数 10），四骨骼网格共 7 个 PRMS。在 `runtime/` 实现 `cb[30]`/`cn[30]`/`cs[S]` 分拆（3 骨骼精确 63 标量、4 骨骼精确位置 + `step`/`mix` 主导骨骼法线 57 标量、危险链路保留 `picaMul`、`GL_FLOAT_VEC3` 活跃长度截断、`Fatal` 写 `E:\oot3d\fatal.txt`），版本升至 `0.4.13`。
- 更新 `tests/pica_test.cpp` 的 `BoneRows()` 覆盖两骨骼、三骨骼无/有 MAD 及 `inversesqrt`/`picaMul` 保护、四骨骼主导法线与负例，`pytest -q tests` 64 passed。
- 构建并签名 `$PHONE/full0413/OoT3D-0.4.13.sisx`（SHA-256 `ff0b8a004d418c0baae5c6f20f862a5e82fbd505fef18b3917043b824c785ec7`，`oot3d.exe` 952,220 B、SHA-256 `db837b5e0ac4238c09a0593b73ee35af28729bb94d1ae94c59f2bb35bdd95378`，134,217,728 B 堆上限与 RM-807 三项设备声明已复验），同步交付至 `Downloads/OoT3D-0.4.13.sisx`。
- RM-807 `dynarmic` 安装（EXE `cmp` 一致）并打开 `dump_shaders=1` 验证：经历标题过场（`title.png`）、选档（`fileselect.png` / `fileselect_slot1.png`）与 Link 树屋（`treehouse1.png` / `treehouse2.png` / `kokiri4.png`），2,192 帧 / 5,100 VBlank / 1,024 DevSound 回调 `underruns=0 overruns=0`，0 条 `FATAL` / panic / `access violation` / `MISSED_RELOC` / `glGetError` / `fatal.txt`，存档 `save00.bin` / `save01.bin` / `system.dat` 哈希与配置已核对恢复。`tools/validate_shaders.py --log` 59 个程序 118/118 全部通过，`glslangValidator -l` 59/59 链接通过（顶点 uniform 峰值 97/128）；其中 `5433c9eb2daf5173` 等全部 5 个三骨骼程序均走 `cb[30]`+`cn[30]`+`cs[28|30]`（共 89 或 91 向量，9 `cb` + 9 `cn` 读，无局部变量复用，内联 `main()` 且保留 `r11` 归一化的 `picaMul`）。待真机实测 `OoT3D-0.4.13.sisx` 与三基址/听感验收。

### 2026-12-13 OoT3D 0.4.14 异常现场保护与干净退场

- 按用户要求增加 GL 错误即刻记录与干净退出保护（见 D53）：在 `renderer.cpp` 加入 `first_draw_pre`/`first_draw_post` 首个新程序绘制 `glGetError()` 检查并接入编译/链接错误处理，在 `gles2_backend.cpp` 加入 `AbortOnGlError`（写入 `E:\oot3d\fatal.txt` 与 `fail_gl.vert`/`.frag`，销毁 `GlesWindowContext`/`WindowSurface` 并 `Kill` 退出，`gAborting` 阻塞并发队列提交），版本升至 `0.4.14`。
- `pytest -q tests` 64 项全部通过（含 `pica_cmd.cpp` 与 `renderer.h` 严格编译检查）。
- 构建并签名 `$PHONE/full0414/OoT3D-0.4.14.sisx`（SHA-256 `4ad5334e53878ced05662df76188a7506095775d26742c6560dde57195fb1983`，`oot3d.exe` 956,920 B、SHA-256 `0320f9492f4f403688e50851aa854b2f5fe7201b3b4e97d081c9102d4c665e95`，134,217,728 B 堆上限与 RM-807 三项设备声明已复验），同步交付至 `Downloads/OoT3D-0.4.14.sisx`。
- RM-807 `dynarmic` 安装（EXE `cmp` 一致），跑通月夜开场（`title.png`）、选档（`fileselect2.png`）与 Link 树屋（`treehouse2.png`），2,100 VBlank / 719 帧 / 448 DevSound 回调 `underruns=0 overruns=0`，58 个程序全部正常，0 条错误，未生成 `fatal.txt`/`fail_gl.*`，`save00.bin` / `save01.bin` / `system.dat` 哈希与 `config.ini` 不变。待 Nokia 808 实测与三基址/听感验收。

### 2026-12-13 0.4.14 真机现场回收与 0.4.15 全路径着色器特化修复

- Nokia 808 真机实测 `OoT3D-0.4.14.sisx`：顺利跑通开场、选档与此前三骨骼 `1285` 场景（总计 136.5 秒、1,441 帧、69,973 次绘制、前 59 个程序全过），在第 60 个程序（`program=59`、`key=9bf3771624460575`、`split=0`、`path=1`、`skin=0x0`、`in=0xff`、`c[39]`、`vs_bytes=10546`、21 个 `if`、13 次 `picaMul`）的 `first_draw_post` 由保护逻辑立即捕获 `err=1285`，完整转储 `E:\oot3d\fatal.txt` 与 `fail_gl.vert`/`.frag` 并销毁窗口/EGL 干净退出，手机未卡死。已归档至 `$PHONE/full0414/`（`fail_gl.vert` 10,546 B SHA-256 `0797aaf92c62120266705f754a0ac03015d2e3ec4a91a74a292313b377518f43`、`fail_gl.frag` 1,373 B SHA-256 `7146a4fd3d39df6ecfd46ad5c29dc7e2005874fb22630d0465bde3073b7f3d64`、`fatal.txt` 415 B SHA-256 `668c370120a8a86649761d26f568fbab91102300aed1180b5e03b7a0c8b8c951`）。
- 依 D54 修改 `runtime/src/gpu/vshader_trans.h`、`runtime/src/gpu/vshader_trans.cpp`（新增 `SkinDecisionMask` 与对非 `SplitSkin` 特化着色器运行 `CleanBody()`/剪枝/内联、`log2`/`exp2` 危害追踪）及 `runtime/src/gpu/renderer.cpp`（缓存 `gDecisionMasks` 并折叠全部 `HasVertexSelector` 路径、规范化未用 TC UV 源位），版本升至 `0.4.15`。
- `tests/pica_test.cpp` 新增 `RigidSpecialization()`，`pytest -q tests` **64/64 通过**（含 `rigid.vert` ES 1.00 校验）。
- 构建并签名 `$PHONE/full0415/OoT3D-0.4.15.sisx`（960,960 B，SHA-256 `fe035621b405b7ebab92ddbed28140dbe3c2fe54d80d2d336787e462f087768e`；`oot3d.exe` 957,932 B，SHA-256 `9e8e120012f21937566238808f6fe0684bc305197b788df8cb84cf5ac6fe6359`；134,217,728 B 堆上限与 RM-807 三项设备声明验证通过），同步交付至 `~/Downloads/OoT3D-0.4.15.sisx`。
- RM-807 EKA2L1 `dynarmic` 安装（EXE `cmp` 一致）并临时开 `dump_shaders=1` 验证：完整跑通开场（`title.png`）、选档（`fileselect.png`）、Link 树屋（`treehouse.png`）并走出树屋进入科奇里森林（`kokiri.png` / `kokiri2.png` / `kokiri3.png` / `kokiri_bottom.png`，总计 5,400 VBlank / 2,274 帧 / 158,346 次绘制 / 1,024 次 DevSound 回调 `underruns=0 overruns=0`）。共生成 78 个程序（9 个 `SplitSkin` 含四骨骼、`max_bytes=5849`、最高 97 个顶点 uniform 向量；58 个刚体程序 `max_bytes=4493`、`max_ifs=1`；2 个单骨骼 `max_bytes=5012`、`ifs=0`；9 个双骨骼 `max_bytes=5648`、`ifs=0`），`validate_shaders.py --log` **156/156 通过**，`glslangValidator -l` **78/78 通过**；日志 0 条 `FATAL`/panic/`access violation`/`MISSED_RELOC`/`glGetError`，未生成 `fatal.txt`/`fail_gl.*`，`config.ini` 与 `save00.bin`/`save01.bin`/`system.dat` 哈希均已还原一致，会话已退出。
- Nokia 808 真机实测 `OoT3D-0.4.15.sisx`：用户反馈已可连续游玩一段时间，画面效果良好（未再复现 `1285` 或系统卡死）；主要问题为真机帧数偏低（涉及大场景切换等 3D 效果时更明显），且低帧时 CPU 占用仅约 50–60%，下一步转向面向真机 GPU/同步阻塞、渲染开销与场景切换的性能优化（`0.4.16`）。

### 2026-12-13 OoT3D 0.4.16 真机低帧与场景切换性能优化

- 按 D55 实施五组性能与场景转换优化并升级至 `0.4.16`（保持 `vshader_trans.cpp` 顶点代码生成及 `first_draw_post` + `AbortOnGlError` GL 保护完全不变）：消除稳态 `CheckFrame` 同步栅栏、`BindFog` 重复 `glTexImage2D` 与 `gWork` 过度唤醒；默认将 `480×400` 2× AA 上屏目标半缩为原生 `240×400`（支持 `config.ini` `aa_2x=1` 对比）并跳过隐藏下屏绘制与 CPU `MemoryFill`；加入 `GlStateCache`、按程序缓存 uniform 与 `light_reg_generation`；通过 `FragmentTexCoordMask` 与 `PassThrough` 规范化减少场景切换着色器编译；`texture.cpp` 启用 16/8 位核心 GLES2 格式、单缓冲倒序解码、`glTexSubImage2D` 与 12 MiB LRU 淘汰；新增 RomFS 64 KiB 预读、60 Hz HID、绝对截止期 `VBlankThread` 与全量 `-O2` + 热路径 `-marm`。
- `tests/pica_test.cpp` 新增 `FragmentCanonicalization()` 与 `Generations()`，`pytest -q tests` **64/64 通过**（`-Wall -Werror` 零告警）。
- 构建并签名 `$PHONE/full0416/OoT3D-0.4.16.sisx`（982,352 B，SHA-256 `b24da8b4a707503e8a2021fb2bc55899ccd92ba6832049ab12461fe0ae784384`；`oot3d.exe` 979,324 B，SHA-256 `8144458b645d99535ddc5d3aaa4cd7e4fe9fa3ad2db6fa9a1e5e6bba78cec686`；134,217,728 B 堆上限与 RM-807 三项设备声明验证通过），同步交付至 `~/Downloads/OoT3D-0.4.16.sisx`。
- RM-807 EKA2L1 `dynarmic` 安装（EXE `cmp` 一致）并临时开 `dump_shaders=1` 验证：完整跑通标题（`title.png`，`/v1/status` 实测 14.99 FPS，对比 `0.4.14` 的 11.97 FPS）、选档（`fileselect.png`）、Link 树屋（`treehouse.png`，17.36 FPS，对比 `0.4.14` 的 11.90 FPS）并走出树屋进入科奇里森林及莎莉亚过场（`kokiri_mid.png` / `kokiri.png` 15.97 FPS），实测森林中按左软键开启与关闭下屏均即时正常显示（`kokiri_bottom.png` / `kokiri_after_toggle.png`），2× 缩 1× 与紧凑 GLES2 纹理格式均未见渲染或颜色异常。本轮总计 9,300 VBlank / 2,422 帧 / 134,230 次绘制，DevSound 至 1,024 回调 `underruns=0 overruns=0`；唯一着色器程序降至 **74 对**（`max_vs_bytes=5658`，`0.4.15` 为 78 对），`validate_shaders.py --log` **148/148 通过**，`glslangValidator -l` **74/74 通过**；日志 0 条 `FATAL`/panic/`access violation`/`MISSED_RELOC`/`glGetError`，未生成 `fatal.txt`/`fail_gl.*`，`config.ini` 与 `save00.bin`/`save01.bin`/`system.dat` 哈希还原一致，会话已退出。待用户在 Nokia 808 实测 `OoT3D-0.4.16.sisx`。

### 2026-12-13 OoT3D 0.4.17 真机 FPS HUD、CSV 性能采集与 EKA2L1 CPU 瓶颈定位

- Nokia 808 实测 `0.4.16` 反馈：明显更流畅且游戏流程正常，但帧数仍低（树屋内尚可，出了树屋到门口平台跑动时明显感觉慢），且慢时 CPU 占用达 **90%+**（已转为 CPU 瓶颈）。按用户需求制作 `0.4.17` 定量诊断版，并先在 EKA2L1 上完成树屋室内与户外门口平台的对比采样。
- 按 [D56](decisions.md) 实现定量诊断工具链：
  - `config_parse.h` 与 `loader.{h,cpp}` 支持 `E:\oot3d\config.ini` < `E:\Private\E56EBA06\config.ini` < `C:\Private\E56EBA06\config.ini` 优先级覆盖；
  - `perf_hud.{h,cpp}` + `perf_hud_layout.h` 实现 5×7 描边位图 HUD（`show_fps=1` 单行 `FPS/MS`，`show_fps=2` 双行含 `D/V/CMD/DRW/TX/SWP/CPU`，居中于 L/R 之间）；
  - `perf_stats.{h,cpp}` + `perf_format.h` + `kernel.{h,cpp}` + `svc_dispatch.cpp` + `srv_fs.cpp` + `srv_dsp.cpp` + `gles2_backend.cpp` + `renderer.cpp` + `texture.cpp` 增加 1 Hz 53 列 `E:\oot3d\perf.csv` 日志（`perf_log=1` 启用，默认双关零开销），未修改 `vshader_trans.cpp`。
- `tests/perf_test.cpp` + `tests/test_perf.py` 覆盖 `ParseIniInt`、`FormatHudLines`、`FormatPerfCsvRow`、`PerfCsvHeader` 与 `BuildHudVertices`，`pytest -q tests` **65/65 通过**（构建及发布后将在提交前再跑一次复核）。
- 构建并签名 `$PHONE/full0417/OoT3D-0.4.17.sisx`（996,048 B，SHA-256 `f880cebb7310f27b9abeeab35317c78f58128f2711adde545dc1d2319e2588c1`；`oot3d.exe` 993,020 B，SHA-256 `535e8aa8d372902f1fe744740479adb35948ad4f4acae659091e8f6a39d2fe39`；134,217,728 B 堆上限与 RM-807 三项设备声明验证通过），同步交付至 `~/Downloads/OoT3D-0.4.17.sisx`。
- RM-807 EKA2L1 `dynarmic` 安装（EXE `cmp` 一致）并验证两套私有 INI 配置：
  1. `E:\Private\E56EBA06\config.ini` 设 `show_fps=2`、`perf_log=1`：截取树屋 `treehouse_hud2.png`（`17.3 FPS 58MS D:40 V:13K / CMD:11 DRW:0 TX:9 SWP:39 CPU:--`）与 5 秒 `sample_treehouse.txt`（归档 `perf_sim_treehouse.csv` 1,201 数据行）；重新跑通选档并走出树屋到户外木平台，消除莎莉亚开场对话后在平台跑动采集 `sample_kokiri.txt`（5 秒，对应 `perf_sim.csv` 第 634–642 行，全文件 660 数据行）与 `kokiri_hud2.png`（`15.6 FPS 64MS D:75 V:31K / CMD:11 DRW:0 TX:4 SWP:46 CPU:--`，总计 74 程序 / 11,218 帧 / 970,689 次绘制 / 5,120 次 DevSound 回调 `underruns=0 overruns=0`）。
  2. 改设 `show_fps=1`、`perf_log=0` 验证单行 HUD（`title_hud1.png` `15.7 FPS  64MS`）及未生成 `perf.csv`。
  3. EKA2L1 四次运行完整切片 `$PHONE/full0417/emulator.log`（4,075 行）0 条 `FATAL`/panic/`access violation`/`MISSED_RELOC`/`glGetError`，未生成 `fatal.txt`/`fail_gl.*`；临时私有 `config.ini` 与 `perf.csv` 已删除，`config.ini.bak`、`save00.bin`、`save01.bin`、`system.dat` SHA-256 核对完全一致，会话已 `exited`。
- EKA2L1 定量对照结论（详情见 [D56](decisions.md)）：从树屋（`total_programs=59`、`33.0–40.0` draws/f、`12.6K` verts/f、`123.5 KB/f` 顶点、每帧 `21–24` 次 `FastHash` = `507–518 KB/f`、`tex_us=3.87–5.25 ms/f`）走到户外门口平台（`total_programs=74`、`75.1–129.0` draws/f、`30.6K–31.0K` verts/f、`407–415 KB/f` 顶点、每帧 **`45–47` 次 `FastHash` = `580–795 KB/f` (`8.82–14.30 MB/s`)**、`tex_us=5.75–7.17 ms/f`、`attr_us` 升 `2.8×–3.3×`），且 `sample` 排除 Mac 软件 GL 渲染后（`GLRendererFloat` 占 `Graphics thread` 58.9%–64.1%），`Symbian OS thread` 活跃 CPU 按每帧仍涨 **+74%**，`dsp_cpu_pct` 由 `7.7%–9.4%` 升至 **`16.2%–18.3%`**。待用户在 Nokia 808 实测 `OoT3D-0.4.17.sisx` 并回传 `E:\oot3d\perf.csv`。


## 2026-12-13 · 0.4.18 macOS Qt 桌面对照（D57）

- EKA2L1 1fc998a29，RM-807、Dynarmic。本地构建后撤回 0004/0005 和 Qt 自动翻译变动。两版安装 EXE 均与构建产物 cmp 一致。保留在 `~/Developer/oot3d-local/m4-phone-1212/desktop` 的 buildqt.log、baseline.sample、18.log（两次启动）、in{17,18}.csv、out{17,18}.csv、out{17,18}.png、move18.png 和 compare.py 可复核。两版从标题进入存档 1、树屋、莎莉亚过场、户外平台，另测新版平台移动。已关闭游戏，两个存档和 system.dat SHA-256 未变。
- show_fps=2、perf_log=1。树屋取移动前末 11 行，34 draws/f。平台取 74 programs、83–84 draws/f、无上传且扫描量低于 580000 B/f 的稳定视角，约 579710 B/f。耗时按总帧数加权，CPU 为各行 total_cpu_pct 均值。

|场景 0.4.17 → 0.4.18|帧数|纹理 ms/f|属性 ms/f|命令 ms/f|CPU|FPS|
|---|---|---|---|---|---|---|
|树屋|339 → 337|3.92 → 1.01|0.33 → 0.15|5.90 → 2.83|29.8 → 21.3%|30.01 → 30.01|
|平台|184 → 154|4.17 → 1.57|0.75 → 0.30|7.76 → 4.90|37.7 → 31.0%|30.01 → 30.01|

- swap_us 在树屋 1.80 → 8.41 ms/f，平台 3.09 → 4.34 ms/f。桌面节拍与等待变化明显，尚不能判断真机 FPS。两次启动前均见 EKA2L1 Invalid bitmap handle to draw，运行日志未见 FATAL、panic、access violation、MISSED_RELOC 或 glGetError，未产生 fatal.txt / fail_gl.*。
- pytest -q tests 65 passed。scripts/phone_build.sh 产物在 full0418，Downloads 副本 cmp 和 phone_sis.py --verify-only 通过，声明 Symbian^3、Belle、Nokia 808。SISX SHA-256 `f2a688dddb6dbd6455be69c650c9279e5f9b81f139c46eb91a0de3d965537980`。等待 808 实测。

## 2026-12-13 · 0.4.19 采样启动修复（D58）

- 用户反馈开启 Downloads/config.ini 后手机启动即退。修复采样访问未创建的 RMutex。旧版在桌面未复现闪退，仍需 808 复测同一配置。
- 本地 Qt RM-807 依次测试 (show_fps, perf_log) = (0,0)、(2,0)、(0,1)、(2,1)，各启动 8 秒均进入开场，截图 HUD 与设置一致。证据在 $PHONE/full0419/{00,20,01,21}.png、desktop.log。未见 panic、access violation、MISSED_RELOC、FATAL、glGetError。01.csv、21.csv 各 7 行数据、53 列，短测部分 CPU 列为 -1。已恢复配置，存档哈希一致。
- 65 tests passed，安装 EXE 及 Downloads 副本 cmp 通过，phone_sis.py --verify-only 确认三项设备声明。OoT3D-0.4.19.sisx SHA-256 df2b897fa852a74ea3d498e73e3048a9882105183c26be97118dc19b6b735d4a。

## 2026-12-13 · 0.4.20 真机低帧优化（D59）

- 用户真机日志归档 $PHONE/full0419/phone.csv，按上一包推定 0.4.19，CSV 自身不带版本。户外稳态 14.88 FPS。新版仍待手机测量。
- 同一 macOS Qt RM-807 Dynarmic 开详细采样，0.4.19 → 0.4.20。$PHONE/full0420/compare.py 分析两个版本的 inside.csv 末 10 窗及 out.csv 首 10 个匹配窗口（75–84 draws/f，579000–581000 B/f，程序数 ≥70，无新编译或上传）。树屋 305 → 306 帧，命令 3.22 → 2.64 ms/f，纹理 1.15 → 0.48。户外平台各 307 帧，80.51 → 82.32 draws/f，命令 4.65 → 2.74 ms/f，纹理 1.51 → 0.38，DSP 440 → 344 µs/块。属性 0.27 → 0.33，绘制 0.165 → 0.171 ms/f。两版均 30.01 FPS，桌面 CPU 部分列为 -1，不能外推真机。
- full0420 的 in.png、out.png、move.png、move.csv 和 desktop.log 记录进档、树屋、莎莉亚过场、平台移动。55 列齐全，未见 panic、MISSED_RELOC、access violation、FATAL、glGetError。关闭游戏后两档和 system.dat 哈希未变。pytest -q tests 65 passed，含 LUT 重写/换行、跨包 uniform 镜像和 CSV 检查。EXE 和 Downloads 包 cmp 通过，phone_sis.py --verify-only 三项设备声明通过。SISX SHA-256 fe1b691beb3b6f539fba457f26746a853ad322cf7e3cb9f2a127e24cfc0ba459。

## 2026-12-13 · 0.4.20 真机数据与 0.4.21 顶点缓存（D60）

- 用户 perf (1).csv（55 列，版本按上次交付推定）已核对并归档 $PHONE/full0420/phone.csv。full0421b/phone_compare.py 同条件重算，旧版 118 帧 / 8414 ms → 新版 325 帧 / 17337 ms，户外 14.02 → 18.75 FPS，约 +34%。取所有 67 程序窗口为 13.86 → 18.74 FPS，室内 58–59 程序、33–43 draws/f、无编译为 18.08 → 21.49 FPS。新版户外匹配窗口等待 22.31 ms/f，GL 绘制 9.85 ms/f，纹理哈希 5.51 ms/f。已记录 D60。
- full0421 为逐字节 memcmp 试验版，不交付。full0421b 为 16 字节分块比对版，pytest -q tests 65 passed（含任一字节变化、非对齐地址、跨帧上传和 CSV 末列测试）。Qt RM-807 树屋内末 10 窗每帧复用 58242 B，属性设置由试验版 0.55 降到 0.29 ms。构建和安装 EXE cmp 通过。
- full0421b/compare.py 采用 D59 的桌面平台窗口筛选。0.4.20 与 0.4.21 各 307 帧，均 30.01 FPS，绘制量 82.32 → 76.00 draws/f，命令 2.74 → 2.69 ms/f，绘制 0.17 → 0.15，属性 0.33 → 0.54。新版复用 251467 B/f，vbuf_bytes 408171 B/f（包含索引），这段没有 VBO 新上传。桌面总耗时接近，不能推断手机收益。证据 in.png、forest.png、out.png、move.png、move.csv、desktop.log。59 列，选档、树屋、科奇里森林、平台走动后关闭会话。
- Downloads 的 OoT3D-0.4.21.sisx 已 cmp 和 phone_sis.py --verify-only，三项机型/平台声明保留，SHA-256 2078c462b00b5de1e29c128b2fb9263bf8d778355a9058fffb64eb57ab0e68c5。待 808 同配置对比，先看 attr_us + draw_us 与 cmd_us 总量，留意图形和帧率回退。

## 2026-12-13 808 第三轮采样与 0.4.22

- perf (2).csv 共 59 列，按交付顺序推定 0.4.21，归档 $PHONE/full0421b/phone.csv。full0422/phone_compare.py 按 D60 筛选，0.4.20 户外 325 帧 / 17337 ms → 221 帧 / 12323 ms，18.75 → 17.93 FPS，室内 21.49 → 20.29。户外命令处理 27.42 → 28.29 ms/f。样本有限，无法归因全部差异。见 D61。
- pytest -q tests 65 passed。scripts/phone_build.sh "$PHONE/full0422" 构建。源码版 Qt EKA2L1 RM-807 Dynarmic 用 cache_mode=2 和默认配置分别经选档、树屋、森林平台移动。full0422/{audit/,}desktop.log 未见 cache audit miss、panic、access violation、MISSED_RELOC、FATAL 或 glGetError。核对 in.png、out.png、move.png，存档三文件 SHA-256 未变。
- full0422/compare.py 户外取至少 70 程序、75–84 draws/f、30.5–31.1K 顶点/f、无编译和普通纹理上传。核对模式 277 帧 → 默认 308 帧，均 30.01 FPS。纹理哈希 579688 → 72173 B/f，顶点比对 258691 → 40500 B/f。默认命令 2.76 ms/f，旧版 2.69 ms/f，绘制数 80.87 对 76.00。仅证实减少扫描，尚无手机提速证据。
- Downloads/OoT3D-0.4.22.sisx 与构建产物 cmp 一致，phone_sis.py --verify-only 三项目标通过，SHA-256 06adad82987c795a44baff3ee9fff23fa502ffc7fa5dde6583d9c7eca524ea33。默认采样 60 列，等待子项未越界。待 808 回传相同路线数据。

## 2026-12-13 808 第四轮采样与 0.4.23

- Downloads/perf (3).csv 已 cmp 归档 $PHONE/full0422/phone.csv，按 60 列与交付顺序推定 0.4.22。full0423/phone_compare.py 同口径，室内 187 帧 / 9217 ms → 305 帧 / 11264 ms（20.29 → 27.08 FPS）。户外 221 帧 / 12323 ms → 419 帧 / 22379 ms（17.93 → 18.72 FPS），22 个匹配窗口，约 76 draws、30701 顶点/f，无编译、普通纹理上传或文件读取。单独排除 77.798 秒的 4 帧窗则为 415 / 21351 ms，19.44 FPS。主结果保留慢窗。
- 户外 cmd_us 28.29 → 20.97 ms/f，hash_us 5.39 → 0.80，attr_us 6.93 → 3.11，wait_us 23.53 → 26.38。纹理哈希 75367 B/f，顶点比对 41426 B/f。混音墙钟 701 µs/块。尚未到 30 FPS，见 D62。
- scripts/phone_build.sh "$PHONE/full0423" 和 pytest -q tests（65 passed）。full0423/diff.cpp 合成数据对照 before.cpp 和新实现，PCM8/16、ADPCM × 三种插值 × 七档速率，各 24 块，含循环，cmp before.bin after.bin 样本与状态相同。测试新增 ADPCM 377 样本跨块核对。
- 源码版桌面 Qt RM-807 Dynarmic 直接替换模拟器 EXE 并 cmp。选档、树屋、森林平台移动截图 in/out/move.png 已查，desktop.log 未见 panic、access violation、MISSED_RELOC、GL 报错或写失败，存档三文件哈希不变。move.csv 全部 66 列、等待分项逐窗加总正确。compare.py 同筛选户外 308 → 307 帧，均 30.01 FPS，80.87 → 80.85 draws/f，混音墙钟 343.9 → 197.6 µs/块。模拟器调度有波动，不能外推手机。
- Downloads/OoT3D-0.4.23.sisx 与构建产物 cmp 一致，phone_sis.py --verify-only 三项目标通过，SHA-256 4704aff1ced0568ca48a56534c0bc19c7eeb23b9dcb75c92cf9771fd6f305608。待 808 原配置和路线验证。

## 2026-12-13 808 第五轮采样与 0.4.24

- Downloads/perf (4).csv 共 57 窗、66 列，已 cmp 归档 $PHONE/full0423/phone.csv，按交付顺序推定 0.4.23。full0424/phone_compare.py 按 D63 重算 0.4.22 → 0.4.23。室内 305 帧 / 11264 ms → 223 帧 / 8065 ms（27.08 → 27.65 FPS），户外 419 帧 / 22397 ms → 295 帧 / 15244 ms（18.71 → 19.35 FPS）。末两窗 17.0 和 14.6 FPS 均保留。户外混音墙钟 674 → 343 µs/块，DSP 线程 CPU 窗均 18.9% → 14.0%。cmd_us 21.18 → 20.47 ms/f，列表 5 以后队列等待 18.89 ms/f。
- scripts/phone_build.sh "$PHONE/full0424" 和 pytest -q tests（65 passed）。full0424/diff.cpp 对照 before.cpp 和当前 pica_cmd.cpp，固定种子合成 100000 条命令，每百条比较一次状态快照流，排除三个 uniform 更新计数器，两版 SHA-1 均为 d9f1d7be3450258faf64cc77d23ae0d314715446。
- 桌面 Qt RM-807 Dynarmic 直接替换 EXE 并 cmp。选档、树屋、平台移动截图 in/out/move.png 已查，desktop.log 未见 panic、access violation、MISSED_RELOC 或 GL 报错。三份存档哈希不变。move.csv 72 列，等待与间隔计数逐窗一致。compare.py 桌面户外两版同为 307 帧，30.01 → 29.97 FPS，命令 2.67 → 2.93 ms/f，未测到提速。新版 307 帧均间隔两个模拟 VBlank，无合并，呈现排队均值 13.77 µs。待手机采样。
- Downloads/OoT3D-0.4.24.sisx 与构建产物 cmp 一致，phone_sis.py --verify-only 三项目标通过，SHA-256 682862919142f91af522976b7ce93b479512b0f79dc01caad48e162603db42f5。

## 2026-12-13 808 第六轮采样与 0.4.25

- Downloads/perf (5).csv 共 62 窗、72 列，已 cmp 归档 $PHONE/full0424/phone.csv，按交付顺序推定 0.4.24。full0425/phone_compare.py 采用 D63。室内 230 帧 / 8164 ms，27.65 → 28.17 FPS。户外 343 帧 / 17447 ms，19.35 → 19.66 FPS。户外命令 20.47 → 20.98 ms/f，属性处理 3.15 → 3.84 ms/f，draw 5.51 ms/f，Swap 1.52 ms/f。帧率小幅变化不足以认定解析优化有效。
- 户外 vb_gap1/2/3/4plus = 0/32/269/42，室内 8/184/38/0，两场景均无合并。户外第 5 列表以后等待 16.97 ms/f。见 D64。
- scripts/phone_build.sh "$PHONE/full0425" 和 pytest -q tests（65 passed），包括索引宽度变化、尾部变化、同帧变动、非对齐与 CSV 格式。
- 源码 Qt 桌面 RM-807 Dynarmic 直接替换 EXE 并 cmp。核对选档后树屋、户外平台和移动截图 in/out/move.png，三份存档哈希不变。compare.py 户外 0.4.24 → 0.4.25 为 29.97 → 30.01 FPS，属性处理 0.53 → 0.49 ms/f。check.py 核验 77 列与分项，匹配 309 帧每帧复用约 14193 个索引的最大值，第 5 列表完成回调返回平均在上次请求后 19.54 ms，309 次均在 33.334 ms 内。桌面数据不能外推 808。
- Downloads/OoT3D-0.4.25.sisx 与构建产物 cmp 一致，phone_sis.py --verify-only 三项目标通过，SHA-256 808bfdd0ad33d6fb16debd88be105994d75d62a8ec8136b4651d2d032035026d。待 808 原配置采样。

## 2026-12-13 808 第七轮采样与 0.4.26

- Downloads/perf (6).csv 共 52 窗 77 列，已 cmp 归档 $PHONE/full0425/phone.csv，按交付顺序推定 0.4.25。full0425/check.py 行与分项检查通过。D63 室内 4 窗 113 帧 / 4099 ms，28.17 → 27.57 FPS。户外 8 窗 163 帧 / 8199 ms，19.66 → 19.88 FPS。另将末 3 窗约 31.1K 顶点纳入共 222 帧 / 11265 ms，19.71 FPS，三周期帧 100/181 在名义时限内。短样本不足以判定提速。
- 户外主样本第 5 个列表完成回调返回均值 30.76 ms，97/163 在 33.334 ms 内，其中 85 个相隔 3 周期。室内均值 17.41 ms。户外无合并，平均呈现排队 0.049 ms，Swap 1.31 ms。D65 记录新统计口径与优先级试验。
- scripts/phone_build.sh "$PHONE/full0426" 和 pytest -q tests 65 passed，含刷新边界、计数器回绕、重置与 CSV 列测试。
- 源码 Qt RM-807 Dynarmic 替换 EXE 后 cmp，核对树屋、户外平台和移动截图 in/out/move.png，存档哈希不变，desktop.log 无 panic、access violation、MISSED_RELOC 或 GL 报错。full0426/check.py 82 列计数通过。桌面户外 307 帧 30.01 FPS，回调返回均值从 19.54 增至 23.25 ms，307 帧均在名义阈值内。桌面无帧率提升，优先级调整有推迟渲染的风险，待真机复测。
- Downloads/OoT3D-0.4.26.sisx 与构建产物 cmp 一致，phone_sis.py --verify-only 三项目标通过，SHA-256 f72995d97933e40633fe57c3afa329b0029c38389a634260a29d3269e71855bb。

## 2026-12-13 808 第八轮采样与 0.4.27

- Downloads/perf (7).csv 66 窗、82 列，cmp 归档 $PHONE/full0426/phone.csv，按交付顺序推定 0.4.26。full0426/check.py 行与计数检查通过。D63 室内 11 窗 338 帧 / 11245 ms，27.57 → 30.06 FPS。户外 14 窗 375 帧 / 14276 ms，19.88 → 26.27 FPS（+32.1%）。保留最后 18.3 FPS 窗，取全部 67 程序无编译和普通纹理上传窗口为 436 帧 26.76 FPS。
- 户外模拟刷新间隔 1/2/3/≥4 依次 0/284/84/7。三周期帧中末次提交 10/84 赶上第二次刷新，末次完成 0/84，末次显示传输完成 1/84。有效墙钟样本 359，平均回调返回 32.36 ms。D66 记录限制与优化。
- scripts/phone_build.sh "$PHONE/full0427" 和 pytest -q tests（65 passed）。llvm-objdump 核对 renderer.cpp.obj 含 usub8、usub16、sel。主机测试使用标量分支，ARM 分支随桌面 EKA2L1 运行。
- Qt 桌面 RM-807 Dynarmic 直接替换 EXE 后 cmp，核对树屋、户外平台和移动截图 in/out/move.png，存档哈希不变。full0427/check.py 核验 90 列。树屋 30.02 FPS，平台 305 帧 30.01 FPS。第五列表平均从上次呈现到提交 22.94 ms，排队 0.146 ms，执行到回调返回 0.013 ms，分项和与 7046332 µs 相等。两版桌面均约 30 FPS，命令处理 2.62 → 2.77 ms/f，未证实提速。
- Downloads/OoT3D-0.4.27.sisx 与构建产物 cmp 一致，phone_sis.py --verify-only 三项目标通过，SHA-256 d6b693f8506cdc2f489c1fd7b10fab91308fd25cc9627fe9b75a142eb0a21ac7。待 808 原配置复测。

## 2026-12-13 808 第九轮采样与 0.4.28

- Downloads/perf (8).csv 67 窗、90 列，cmp 归档 $PHONE/full0427/phone.csv，按上版交付推定 0.4.27。full0427/check.py 通过。D63 室内 11 窗 333 帧 / 11104 ms，30.06 → 29.99 FPS。户外 18 窗 500 帧 / 18426 ms，26.27 → 27.14 FPS（+3.3%），保留末窗 18.6 FPS。全部 67 程序无编译、无普通纹理上传窗口 496 帧 26.94 FPS。
- 户外 vb_gap1/2/3/4plus = 0/409/85/6，未合并。属性 3.79 → 2.98 ms/f，绘制 4.87 → 5.61 ms/f，总命令 19.84 → 19.63 ms/f，无法归因全部帧率差异。D67 记录 470 帧三段时间与新指标。
- scripts/phone_build.sh "$PHONE/full0428" 和 pytest -q tests 65 passed，覆盖等待对象变化、时间段裁剪、累加和 CSV 末列。
- 源码版 Qt RM-807 Dynarmic 直接替换 EXE 后 cmp，核对树屋、平台、移动截图 in/out/move.png，存档哈希不变。full0428/check.py 104 列计数通过。树屋 30.02 FPS，平台 307 帧 30.01 FPS。平台前四个列表分项加总 7021175 µs 与末次提交总时间相同，均为非三周期样本，桌面未测出帧率差异。
- Downloads/OoT3D-0.4.28.sisx 与构建产物 cmp 一致，phone_sis.py --verify-only 三项目标通过，SHA-256 30b85a39fc1978b775a0e895bf89aff240353b3a5dd2791809b11a73673c43ac。待 808 原配置复测。

## 2026-12-13 0.4.28 手机采样与 0.4.29 第二列表计时

- Downloads/perf (9).csv 61 窗 104 列，按上版交付推定 0.4.28，cmp 归档 $PHONE/full0428/phone.csv，check.py 通过。按 D63 手机树屋 8 窗 240 帧 / 8069 ms，29.99 → 29.74 FPS。户外 13 窗 349 帧 / 13261 ms，27.14 → 26.32 FPS。保留末窗 17.8 FPS，仅排除此窗为 27.03 FPS，单次样本无法判定版本退化。
- 户外 vb_gap1/2/3/4plus = 0/264/80/5，无合并。三周期中仅 9 帧在第二次刷新处理前提交完，0 帧完成全部列表。第二列表在末次提交前的均值差约 6.29 ms，见 D68。
- scripts/phone_build.sh "$PHONE/full0429" 成功，pytest -q tests 65 passed。Downloads/OoT3D-0.4.29.sisx 与产物 cmp 一致，phone_sis.py --verify-only 三项目标通过，SHA-256 36251d4bc919131f95efdf9e0fe93cb1bd7713e875d4bad6969bdc6b8a40cde1。
- 本地源码版 macOS Qt EKA2L1 RM-807 Dynarmic 直接替换 EXE 后 cmp，核对 full0429/in.png、out.png、move.png。树屋 10 窗 305 帧 30.01 FPS，平台静止 out.csv 9 窗 276 帧 30.01 FPS，第二列表墙钟 2.15、线程 CPU 2.00 ms/f，均非三周期。move.csv 110 列校验通过。desktop.log 未见 panic、access violation、MISSED_RELOC 或 GL 错误，三份存档哈希不变。桌面已在帧率上限，手机收益未知。

## 2026-12-13 0.4.29 手机采样与 0.4.30 程序键缓存

- Downloads/perf (10).csv 64 窗 110 列，按交付推定 0.4.29，cmp 归档 $PHONE/full0429/phone.csv，check.py 通过。按 D63 树屋 8 窗 245 帧 / 8155 ms，29.74 → 30.04 FPS。户外 16 窗 414 帧 / 16332 ms，26.32 → 25.35 FPS。vb_gap1/2/3/4plus = 0/263/150/1，无合并。uniform_us 2.90 → 2.80 ms/f，cmd_us 20.08 → 20.52 ms/f，未证实净收益。
- full0430/segments.py 将户外匹配窗口按累计程序数分段，前 4 窗 82 帧 / 4116 ms，19.92 FPS，后 12 窗 332 帧 / 12216 ms，27.18 FPS。两段绘制量相近。后段第二列表三周期帧比其余帧多用约 3.94 ms 线程 CPU，见 D69。
- scripts/phone_build.sh "$PHONE/full0430" 成功。pytest -q tests 65 passed，覆盖程序键输入变化、分组累加和 CSV 列顺序。Downloads/OoT3D-0.4.30.sisx 与构建产物 cmp 一致，phone_sis.py --verify-only 三项目标通过，SHA-256 9818e667a75a58bae244367bccc2467e25bd2487772bd0417c40bf576570671a。
- 本地源码版 macOS Qt EKA2L1 RM-807 Dynarmic 替换 EXE 并 cmp。full0430/stable.py 对照上版，树屋 306 帧 30.01 FPS，户外静止 275 帧 30.01 FPS，缓存分别命中 34/34、76/76 次每帧，prog_us 分别 208.65 → 183.95、360.71 → 339.52 µs/f。核对 in/out/move.png。out.csv 和 move.csv 的 123 列及分项和校验通过。desktop.log 未见 panic、access violation、MISSED_RELOC 或 GL 错误，三份存档哈希未变。待真机复测。

## 2026-12-13 0.4.30 手机采样与 0.4.31 分散缓存复查

- Downloads/perf (11).csv 61 窗 123 列，按交付推定 0.4.30，cmp 归档 $PHONE/full0430/phone.csv，check.py 通过。树屋程序数只有 57，full0431/phone_compare.py 将室内程序下限从 58 放宽至 57，其他条件不变，10 窗 305 帧 / 10154 ms，30.04 FPS。户外按 D63 含末窗 17.5 FPS 共 19 窗 521 帧 / 19314 ms，25.35 → 26.98 FPS。上版后段 27.18 FPS，本次后段 26.88 FPS，样本组成不同，不能把整体差值都归于缓存。
- 户外 vb_gap1/2/3/4plus = 0/420/95/6，无合并。哈希复用 37655/39396 次绘制，prog_us 1.55 → 1.17 ms/f。第二列表慢帧差值主要出现在属性、纹理两段，详见 D70。
- scripts/phone_build.sh "$PHONE/full0431" 成功，pytest -q tests 65 passed。Downloads/OoT3D-0.4.31.sisx 与构建产物 cmp 一致，phone_sis.py --verify-only 三项目标通过，SHA-256 582a79881706533e18bf6e2030415ec25485bae17c7b34c75517c4247f06b19d。
- 本地源码版 macOS Qt EKA2L1 RM-807 Dynarmic 替换 EXE 并 cmp，核对 full0431/in.png、out.png、move.png。stable.py 树屋 304 帧和平台 276 帧均 30.01 FPS。平台前 9 个匹配窗单帧校验平均 114113 B，峰值 227324 B，上版平均 112395 B、未记录峰值。out.csv 和 move.csv 的 128 列检查通过，desktop.log 未见 panic、access violation、MISSED_RELOC 或 GL 错误，存档哈希不变。待真机采样。

## 2026-12-13 0.4.31 手机采样与 0.4.32 校验时序

- Downloads/perf (12).csv 72 窗 128 列，按上版交付推定 0.4.31，cmp 归档 $PHONE/full0431/phone.csv，check.py 通过。沿用上版筛选，树屋 14 窗 426 帧 / 14201 ms，30.00 FPS。户外 21 窗 582 帧 / 21404 ms，26.98 → 27.19 FPS，三周期占比 95/521 → 103/582（18.2% → 17.7%）。vb_gap1/2/3/4plus = 0/474/103/5，无合并。
- 户外每帧平均校验 119566 B，峰值 854659 B。第二列表三周期与其他有效样本的校验量均值分别 457803、11606 B。0.4.31 的首次分配不能保证后续复查始终错开，见 D71。
- scripts/phone_build.sh "$PHONE/full0432" 成功，pytest -q tests 65 passed。Downloads/OoT3D-0.4.32.sisx 与产物 cmp 一致，phone_sis.py --verify-only 三项目标通过，SHA-256 4528d9740952e5f845c15a8311ee89e1a18d5cd0481479b905aa123df54bad7c。
- 本地源码版 macOS Qt EKA2L1 RM-807 Dynarmic 替换 EXE 并 cmp，核对 full0432/in.png、out.png、move.png。stable.py 树屋 306 帧、平台 276 帧均 30.01 FPS。平台校验峰值 227324 → 211697 B，第二列表平均每帧周期复查 75917 B、页变化 0 B。树屋和平台 cmd_us 分别 1.26 → 1.61、2.06 → 2.68 ms/f。单轮桌面结果不能确认真机收益。move.csv 132 列校验通过，desktop.log 未见 panic、access violation、MISSED_RELOC 或 GL 错误，存档哈希不变。

## 2026-12-13 0.4.32 手机采样与 0.4.33 缓存连续性

- Downloads/perf (13).csv 81 窗 132 列，按交付推定 0.4.32，cmp 归档 $PHONE/full0432/phone.csv，check.py 通过。沿用上版筛选，树屋 15 窗 455 帧 / 15195 ms，29.94 FPS。户外 25 窗 695 帧 / 25355 ms，27.19 → 27.41 FPS，三周期占比 103/582 → 116/695（17.7% → 16.7%）。vb_gap1/2/3/4plus = 0/574/116/5，无合并。
- 户外平均校验 119566 → 139832 B/f，峰值 854659 → 840835 B。第二列表三周期帧平均 22.18 → 19.47 ms，其余有效帧 15.54 → 16.18 ms。页变化校验均为零，见 D72。
- scripts/phone_build.sh "$PHONE/full0433" 成功，pytest -q tests 65 passed。Downloads/OoT3D-0.4.33.sisx 与构建产物 cmp 一致，phone_sis.py --verify-only 三项目标通过，SHA-256 d9155b574f1a24bcf3b4babf61d346a9e949011370b58a7ba865c22ac3103e3c。
- 本地源码版 macOS Qt EKA2L1 RM-807 Dynarmic 替换 EXE 后 cmp，核对 full0433/in.png、out.png、move.png。stable.py 树屋 307 帧和平台 275 帧均 30.02 FPS，两个样本均无空呈现。平台平均 80.85 draws/f，高于上版 76，校验峰值 225792 B。桌面没有复现假设条件，不能证实优化收益。move.csv 136 列校验通过，desktop.log 未见 panic、access violation、MISSED_RELOC 或 GL 错误，存档哈希不变。

## 2026-12-13 0.4.33 手机采样与 0.4.34 呈现队列顺序

- Downloads/perf (14).csv 78 窗 136 列，按交付推定 0.4.33，cmp 归档 $PHONE/full0433/phone.csv，check.py 通过。沿用上版筛选，树屋 15 窗 455 帧 / 15169 ms，30.00 FPS。户外 17 窗 460 帧 / 17412 ms，27.41 → 26.42 FPS，三周期比例 116/695 → 125/460（16.7% → 27.2%）。vb_gap1/2/3/4plus = 0/335/125/0，无合并。
- 户外校验平均 139832 → 113191 B/f，峰值 840835 → 331489 B。第二列表三周期帧均值 19.47 → 18.45 ms，其他有效帧 16.18 → 16.11 ms，总命令 19.65 → 19.62 ms/f。两组校验量接近，空呈现 20 次，见 D73。
- scripts/phone_build.sh "$PHONE/full0434" 成功，pytest -q tests 65 passed。Downloads/OoT3D-0.4.34.sisx 与产物 cmp 一致，phone_sis.py --verify-only 三项目标通过，SHA-256 ca3d37f8326a1150170ae041a7e6d345fc2ebf89bd56b70621f67b883d5d6957。
- 本地源码版 macOS Qt EKA2L1 RM-807 Dynarmic 替换 EXE 后 cmp。首次自动移动未走到门口（first.csv），重跑选档后出门并完成对话和平台移动，核对 full0434/in.png、out.png、move.png。stable.py 树屋 308 帧、平台 277 帧均 30.02 FPS。两次均未触发后到命令积压，需真机确认。move.csv 138 列检查通过，desktop.log 未见 panic、access violation、MISSED_RELOC、队列满或 GL 错误，三份存档哈希不变。

## 2026-12-13 0.4.34 手机采样与 0.4.35 常量上传

- Downloads/perf (15).csv 76 窗 138 列，按交付推定 0.4.34，cmp 归档 $PHONE/full0434/phone.csv，check.py 通过。树屋 306 帧 / 10195 ms，30.01 FPS。D63 户外 406 帧 / 16226 ms，26.42 → 25.02 FPS，三周期 162 帧，空呈现 0。呈现排队从 1.50 降到 0.42 ms/f。
- full0435/fairy.py 另计 76.522–87.639 s 高绘制量区间，261 帧 / 11113 ms，23.49 FPS。83.622–86.625 s 的 60 帧全部跨三个刷新周期，无积压，无编译和普通纹理上传，cmd 25.17、uniform 3.83、draw 7.13、swap 13.67 ms/f。前两项渲染分项已包含在 cmd 内。与用户描述吻合，无法确认召唤的确切时刻。
- scripts/phone_build.sh "$PHONE/full0435" 成功，pytest -q tests 65 passed。Downloads/OoT3D-0.4.35.sisx 与产物 cmp 一致，phone_sis.py --verify-only 三项目标通过，SHA-256 f19f39885ba3b397d0ffbb5b89964f2e8b300217ec1709e2c40d467146cb690f。
- 本地源码版 macOS Qt EKA2L1 RM-807 Dynarmic 替换 EXE 后 cmp，核对 full0435/in.png、out.png、move.png、fairy.png、hold.png。stable.py 树屋 308 帧、平台 276 帧均 30.01 FPS，平台每帧 c 数组上传 2041 行，省下 372 行。移动后长按 4（L，pad_mask=512），进入视角切换并看到精灵。131.498–137.665 s 共 185 帧 30.00 FPS、82 draws/f，上传 2124 行、节省 428 行/f。松开后回到 75 draws/f。未复现手机掉到 20 FPS。该轮模拟器 gpu_cpu_pct=-1，第二列表 CPU 配对计数为零，不能用其分项比较。move.csv 142 列检查通过，desktop.log 未见 panic、access violation、MISSED_RELOC、队列满或 GL 错误，存档哈希不变。

## 2026-12-13 0.4.35 手机采样与 0.4.36 逐绘制计时对照

- Downloads/perf (16).csv 93 窗 142 列，按交付推定 0.4.35，cmp 归档 $PHONE/full0435/phone.csv，check.py 通过。树屋 457 帧 / 15312 ms，29.85 FPS。D63 户外 580 帧 / 23439 ms，25.02 → 24.75 FPS。c 数组每帧上传 2048 行、省 357 行。高绘制量 456 帧 / 17262 ms，23.49 → 26.42 FPS，上传 2131 行、省 445 行。不能从不同场景构成的单次对比归因。
- full0436/windows.py 对 perf (16) 按时间分段。67.448–76.649 s 普通负载 20.00 FPS，随后 6 窗 28.24。83.779–92.946 s 高绘制量 25.10，随后 2 窗 29.25。95.979–104.079 s 高绘制量 27.91，随后 3 窗 29.50。按键见 D75。
- scripts/phone_build.sh "$PHONE/full0436" 成功，pytest -q tests 65 passed。Downloads/OoT3D-0.4.36.sisx 与产物 cmp 一致，phone_sis.py --verify-only 三项目标通过，SHA-256 9afcc861424c871ee1f780cf62a3dc5590faa3a2c791875e8bc7c3ee4a5e0156。
- 本地源码版 macOS Qt EKA2L1 RM-807 Dynarmic 替换 EXE 后 cmp，核对 full0436/in.png、out.png、fairy.png、move.png。按 ok（A，pad_mask=1）两次，精灵出现，绘制量从约 76 升至 83–84 次/f。windows.py 对 move.csv 高绘制量未计时 184 帧、计时 214 帧均 30.01 FPS，cmd 均值 2.203 vs 2.253 ms/f。未复现手机低帧。check.py 通过 143 列与开关周期检查，desktop.log 未见 panic、access violation、MISSED_RELOC、队列满或 GL 错误，存档哈希不变。

## 2026-12-13 0.4.36 手机 ABBA 采样与 0.4.37 静态索引缓冲

- Downloads/perf (1).csv 新文件 94 窗 143 列，按交付和开关顺序推定 0.4.36，cmp 归档 $PHONE/full0436/phone.csv，check.py 通过。windows.py 关闭/开启逐绘制计时分别为树屋 29.99/30.03、普通户外 22.84/21.38、高绘制量 19.90/20.16 FPS。普通户外用 74–79 draws/f 和 30500–31300 顶点/f，顶点上限较 D63 放宽。每组排除编译和普通纹理上传窗口。
- 73.444–107.247 s 期间 676 帧 / 33790 ms，全部三周期。前 163 帧在首次户外 A 键窗口前，随后有两段高绘制量。D76 记载命令和线程时间变化。不能单凭平均 FPS 确定采样损耗。
- scripts/phone_build.sh "$PHONE/full0437" 成功，pytest -q tests 65 passed。
- Downloads/OoT3D-0.4.37.sisx 与构建件 cmp 一致，phone_sis.py --verify-only 通过三项目标，SHA-256 5226a316c23606f4acd1d01e3893c3a34cd4fb69a0c61f9cae4cc06483384cc5。沿用 Downloads/config.ini。
- 本地 Qt EKA2L1 RM-807 Dynarmic 首轮未走出树屋（first.csv）。第二轮核对 full0437/{in,out,fairy,move}.png，A 后精灵出现，绘制量 76 → 84。stable.py 户外 275 帧平均每帧 EBO 复用 4500 字节，新增上传 0。windows.py 对 move.csv 逐绘制计时关/开普通户外 30.01/30.01，高绘制量 30.02/30.00 FPS。第二轮线程 CPU 探针 -1，按缺测处理。check.py 146 列及周期检查通过，desktop.log 未见 panic、access violation、MISSED_RELOC、队列满或 GL 报错，三份存档哈希未变。桌面未复现持续低帧，待 808 验证收益。

## 2026-12-13 0.4.37 手机固定计算探针与 0.4.38 常量比较

- Downloads/perf.csv 82 窗 146 列，依字段和交付推定为 0.4.37，cmp 归档 $PHONE/full0437/phone.csv，check.py 通过。windows.py 逐绘制计时关/开，树屋 30.02/30.04、普通户外 26.68/27.33、高绘制量 26.93/25.81 FPS。
- 以 uptime_ms 分段，左开右闭，FPS 用帧数除以 sec_ms 累计秒数。60.674–65.760 s 102 帧 20.06 FPS，101 帧三周期。66.788–75.955 s 260 帧 28.37 FPS。75.955–79.023 s 含户外 A 键窗口，91 帧 29.68 FPS。79.023–85.156 s 151 帧 24.62 FPS。86.173–97.436 s 330 帧 29.31 FPS。各段 EBO 均复用 4500 B/f，无移动方向数据。末窗 19.7 FPS，未观察到后续走向。
- scripts/phone_build.sh "$PHONE/full0438" 成功，pytest -q tests 65 passed。Downloads/OoT3D-0.4.38.sisx 与构建件 cmp 相同，phone_sis.py --verify-only 三项目标通过。SHA-256 12c7ce1032cd981ac01d3d36acfc4765d082417e2f4f00635fdf6204ef8ee531。
- Mac Qt EKA2L1 首轮树屋导航未出门，第二轮换帧等待过长导致自动输入错过选档，结束应用后重启测试实例。第三轮 RM-807 Dynarmic 核对 full0438/{in,out,fairy,move}.png。report.py 对 move.csv 按 restored_rows / (uniform_rows + restored_rows) 计算，树屋 707 帧节省 28.1%，户外 557 帧 14.6%，高绘制量 222 帧 13.4%。对应 23.07、27.22、27.19 FPS，低于上轮桌面，换帧等待波动，未隔离主机影响或排除回归。check.py 校验 147 列通过，desktop.log 无 panic、access violation、MISSED_RELOC、队列满或 GL 报错。三份存档哈希不变。真机待测。

## 2026-12-13 性能优化回顾

- [808 性能优化回顾](performance-808.md) 汇总 D16–D77 相关工作。运行 python3 "$PHONE/full0438/history.py" 统一重算 0.4.19–0.4.37 共 19 份手机日志，0.4.21 取 full0421b。核对表格版本连续，0.4.37 普通户外 716 帧、高绘制量 242 帧，与 report.py 一致。0.4.38 仅有桌面证据。本次未改运行时代码。

## 2026-12-13 0.4.38 手机回归与 0.4.39 同包对照

- Downloads/perf (2).csv 92 窗 147 列，按交付和字段推定 0.4.38，cmp 归档 $PHONE/full0438/phone.csv，check.py 通过。report.py 树屋 439 帧 20.25 FPS、普通户外 402 帧 22.94、高绘制量 259 帧 20.97。比较内容分别少传 25.2%、11.1%、10.4%。树屋有 75 帧间隔至少四次刷新。80.023–86.172 s 连续 123 帧全部间隔三次刷新，仅 1 帧在第二次刷新处理前已提交第五列表，早于 92.274 s 结束的户外 A 键窗口。详见 D78。
- scripts/phone_build.sh "$PHONE/full0439" 成功，pytest -q tests 65 passed。Downloads/OoT3D-0.4.39.sisx 与产物 cmp 一致，phone_sis.py --verify-only 通过三项目标，SHA-256 62386ab9a72d72d8117f051202799abfa6be59293b62916ee2478bd7d1695726。
- Mac Qt EKA2L1 RM-807 Dynarmic 核对 full0439/{in,out,fairy,move}.png。move.csv 通过 check.py 151 列与两种开关周期检查。ab.py 普通户外关/开比较 306/278 帧均 30.01 FPS，上传 2040.51/1736.29 行每帧。高绘制量 60/122 帧为 30.00/30.01 FPS。线程 CPU 配对样本 0，无法据此验证长停顿归因。desktop.log 未见 panic、access violation、MISSED_RELOC、队列满或 GL 错误，三份存档哈希一致。待 808 实测。

## 2026-12-13 0.4.39 真机同包结果与 0.4.40 清理

- Downloads/perf (3).csv 113 窗 151 列，按交付和字段推定 0.4.39，cmp 归档 $PHONE/full0439/phone.csv。check.py 通过，ab.py 按比较关/开，树屋 425/393 帧 29.95/29.81，普通户外 303/331 帧 24.84/24.87，高绘制量 116/119 帧 22.32/23.11 FPS。树屋匹配窗口未复现前次长停顿。普通户外仅末窗 3 个长样本，合计墙钟 128125 µs、CPU 35279 µs。96.033–101.183 s、116.534–120.684 s 各 103、83 帧连续三周期，均无长样本，详见 D79。
- 清理逐行比较、仅索引快照模式和旧高优先级开关后，scripts/phone_build.sh "$PHONE/full0440/clean" 成功，pytest -q tests 65 passed。Downloads/OoT3D-0.4.40.sisx 与 clean 产物 cmp 一致，phone_sis.py --verify-only 三项目标通过，SHA-256 4b1c22f30ecc12f2b8578ad24b128a37143f3f2c2cdcfa3ba06a8e5e1b9c2dde。上一级未清理的本地试构建未交付。
- 本地源码版 Mac Qt EKA2L1 RM-807 Dynarmic 安装 clean EXE 后 cmp，核对 full0440/{in,out,fairy,move}.png。move.csv 通过 check.py 152 列及交替开关检查。ab.py 普通户外缓存关/开 29.93/30.02 FPS，开时每帧 605.97 次设置省 308.83 次，高绘制量 29.93/30.00 FPS，每帧 665.18 次省 346.74 次。desktop.log 无 panic、access violation、MISSED_RELOC、队列满或 GL 错误，三份存档哈希不变。待真机测净收益。

## 2026-12-13 0.4.40 手机顶点属性缓存对照

- Downloads/perf (4).csv 94 窗 152 列，按交付及字段推定 0.4.40，cmp 归档 $PHONE/full0440/phone.csv。check.py 通过。ab.py 缓存关/开树屋 184/183 帧 29.90/30.07、普通户外 332/420 帧 23.00/24.32、高绘制量 144/101 帧 23.61/25.16 FPS。两类户外开时每帧省 307.50/605.33、341.09/659.09 次调用。匹配窗长停顿计数均为零。
- 普通户外关/开命令 21.526/20.858 ms，第二列表 CPU 11.332/10.956 ms，逐绘制计时窗口属性处理 3.540/3.212 ms。probe_cpu_us ≤190 的窗口 25.88/26.93 FPS，其余 20.14/21.36。399 个三周期帧中 361 个在第二次刷新处理时未提交完第五列表。保留缓存，尚未达到稳定 30 FPS。仅更新文档。

## 2026-12-13 0.4.41 常量上传范围

- 0.4.40 慢帧拆分见 D80。scripts/phone_build.sh "$PHONE/full0441" 与 pytest -q tests 成功（65 passed）。Downloads/OoT3D-0.4.41.sisx 与产物 cmp 一致，phone_sis.py --verify-only 三项目标通过，SHA-256 1e05eaa00e1c212c0528d6f95031b03fef1233b83ba353a1865e6e9358de5b76。
- Mac Qt EKA2L1 RM-807 Dynarmic 核对 full0441/{in,out,fairy,move}.png，move.csv 通过 check.py。查询 48 次，prefix_rows 合计 0。EKA2L1 drivers/src/graphics/shader.cpp 的 search_binding 只额外匹配 [0]，桌面只覆盖从零上传。desktop.log 未见 panic、access violation、MISSED_RELOC、队列满或 GL 错误，三份存档哈希一致。独立 Mac CGL 测试 full0441/range.c（clang -framework OpenGL）从 1–95 行分别开始部分更新，逐次读回 96 行首分量均匹配。808 仍待验证。

## 2026-12-13 0.4.41 手机范围上传验证

- Downloads/perf (5).csv 129 窗 152 列，按表头和交付推定 0.4.41，cmp 归档 $PHONE/full0441/phone.csv。check.py 通过。全程 38 次起点查询，累计省 822743 行。ab.py 关/开树屋 244/152 帧 30.03/29.70，普通户外 669/658 帧 24.32/24.78，高绘制量 204/260 帧 22.01/23.07 FPS。
- 普通户外开时每帧上传 1397.08 行、省前缀 650.09 行。仅逐绘制计时窗 uniform_us 4.006/3.393 ms，全部匹配窗 cmd_us 20.812/20.321 ms。两类户外 6 个第二列表长样本均在关闭组。排除有长样本的窗口，普通户外 24.50/24.78，高绘制量 22.30/23.07 FPS。普通户外 566 个三周期帧中 486 个在第二次刷新处理前未提交完第五列表。一次对照不足以推断稳定提速。本次仅更新文档。

## 2026-12-13 0.4.42 提交和调度诊断，前台拨号与挂机键

- 0.4.41 重新按三周期和其他样本拆分，见 D81。带按键的最终版 scripts/phone_build.sh "$PHONE/full0442/keys" 成功，pytest -q tests 65 passed。Downloads/OoT3D-0.4.42.sisx 与 keys 产物 cmp 一致，phone_sis.py --verify-only 三项目标通过。SHA-256 1e202515aaa05ceb32fa44324d245a26abdac421cfb7b764892e7ee664e39a24。
- Mac Qt EKA2L1 RM-807 Dynarmic，keys EXE cmp，通过 0xc4 切到选档与户外副屏（含 800 ms 长按），再次按下恢复上屏，0xc5 后日志 window close requested、session closed、fatal null。核对 full0442/{call,in,out,bottom,fairy}.png，存档三项哈希未变，desktop.log 未见 panic、access violation、MISSED_RELOC、GL 报错或队列满。move.csv 通过 check.py 166 列验证。report.py 普通户外 283 帧 27.78 FPS，三周期/其他提交前 12.575/9.156、排队 14.506/7.190、其中呈现重叠 13.286/5.905 ms。2532 次 relay 通知平均恢复 5 µs、重取锁 1 µs。桌面 Swap 受主机影响，不代表 808；手机还需确认按键是否由系统投递。

## 2026-12-13 0.4.42 真机采样

- Downloads/perf (6).csv 85 窗 166 列，按字段和交付推定 0.4.42。cmp 归档 $PHONE/full0442/phone.csv，check.py 通过。report.py 和 split.py 分组结果见 D83。树屋 307 帧 30.01、普通户外 772 帧 28.01、高绘制量 222 帧 27.31 FPS。普通户外 75 个三周期间隔中 35 次在第二次刷新处理前提交完 5 个列表，仅 5 次完成。另有 9 个至少四周期间隔。仅更新文档，未改挂机行为。

## 2026-12-13 交接与挂机键回归

- 代码提交 c6c0893，包含 0.4.17 后累计的 runtime 和测试，以及移除挂机键退出逻辑。源码保留 0.4.42 版本号，未重打 Downloads 基线包。
- symbian app build --project .（runtime 目录）和 pytest -q tests 通过，65 passed。SDK Python 执行 tools/phone_heap.py 后核对 128 MiB 和安装 EXE。Mac 桌面 Qt EKA2L1 RM-807 两次发送 0xc5 未触发退出，0xc4 切屏及恢复正常，之后通过控制 API 关闭。证据 $PHONE/full0442/default-keys/{call.png,return.png,desktop.log}，无 panic、access violation、MISSED_RELOC 或 FATAL，存档三项哈希不变。未在手机复测此源码版本。

## 2026-12-13 0.4.43 性能排查诊断构建与桌面验证

- 依 [D85](decisions.md) 实现 253 列性能诊断版本（`runtime/symbian.toml` 升至 `0.4.43`），保持渲染、调度、60 Hz VBlank 与 D84 挂机键行为不变。新增 `tests/perf_test.cpp` 覆盖 `OverlapUs`、`ListTiming::First` 切分与重叠恒等式、`Gap3Bucket`、`LongList2Stats` 与 253 列格式化，`pytest -q tests` **65 passed**（`-Wall -Werror` 零告警）。
- `scripts/phone_build.sh "$PHONE/full0443"` 构建并签名成功，保留 `Downloads/OoT3D-0.4.42.sisx` 基线未替换，同步交付 `~/Downloads/OoT3D-0.4.43.sisx`（1,039,472 B，SHA-256 `817eb44f6c2a4061a200b070dd9042f9fb33a70d3fc1dd7db2c9f6fc1c2d2849`）与构建件 `cmp` 一致；`oot3d.exe`（1,036,444 B，SHA-256 `77b59030fb939932cb7bc761e4481e14ddbf073d8fd6049c7e704942a6bc6552`）已验证 128 MiB 堆上限，`tools/phone_sis.py --verify-only` 三项目标（Symbian^3、Symbian Belle、Nokia 808 PureView）通过。
- Mac 桌面 Qt EKA2L1（RM-807、Dynarmic、端口 18767、`perf_log=1`、`show_fps=2`）安装 EXE 并 `cmp` 一致，跑通标题、选档、树屋（`in.png` / `inside.csv` 63 行）、走出树屋对平台（`out.png`）、唤出精灵（`fairy.png`）及平台移动（`move.png` / `move.csv` 262 行、累计 72 程序），随后通过控制 API 干净关闭。$PHONE/full0443/check.py 对 `inside.csv` 与 `move.csv` 的全部 253 列恒等式校验通过；`desktop.log`（390 行）无 panic、access violation、`MISSED_RELOC`、`FATAL`、`GL_ERROR`、`GPU queue full` 或 `perf write error`，存档 `save00.bin` / `save01.bin` / `system.dat` SHA-256 校验全部 `OK`。
- `$PHONE/full0443/report.py` 与 `split.py` 桌面摘要：树屋 131 窗 2,434 帧 18.04 FPS、普通户外 31 窗 635 帧 19.82 FPS、高绘制量 25 窗 515 帧 20.05 FPS；普通户外 `present=172 µs`（top 16、bot 0、pad 50、hud 88）、`gap3`/`other`（n=190/445）`take` 66/67、`p_draw` 166/176、`p_swap` 18104/21629、`house` 121/127、`poll` 12/12、`wait` 3785/2565 µs、全部重叠落在 `ov_swap`（12659/18664 µs）、`g3_late` 189 / `g3_pend` 1、`relay` 5,671 次平均 6.1/1.6 µs、`wait` 1,659 次 968.4/0.5 µs（慢唤醒 423 次）、`arbiter` 4,847 次 898.9/0.4 µs（慢唤醒 1,357 次）；全部 `dt1` 窗口 `vbo_check_us=515,419` / `attr_us=1,270,902` µs。桌面 `GetCpuTime` 缺测（`swap_cpu_n=0`、`probe_cpu_us=-1`）且受主机调度影响，真机数据待用户安装 `Downloads/OoT3D-0.4.43.sisx` 实采回传。

## 2026-12-13 0.4.43 真机采样（253 列诊断）

- `Downloads/perf (7).csv` 93 窗 253 列，SHA-256 `2faaae8315ca1acdef8dc6116ddbfb6c1825aaa6a59797b1a93926b0e9a0a95f`，与归档 `$PHONE/full0443/phone.csv` `cmp` 一致，`$PHONE/full0443/check.py` 全部恒等式通过。`$PHONE/full0438/history.py` 口径：树屋 3 窗 91 帧 30.01、普通户外 27 窗 731 帧 26.68（`cmd` 19.23 ms、`gap3` 22.2%）、高绘制量 9 窗 217 帧 23.60 FPS。
- `split.py` 与 `report.py` 关键指标：聚焦普通户外 26 窗 709 帧 26.88 FPS（`dt0` 13 窗 366 帧 27.76 / `dt1` 13 窗 343 帧 25.99，新增逐绘制计时带来约 `0.58 ms/f` GPU CPU 开销；`long_l2_n=0`）；唯一户外 `long_l2` 发生在末窗 `t=109.303 s`（22 帧 21.61 FPS），与 `focus_lost_n=1`（`focus_lost_ms=108396, unfocused=1`）精确重合（`wall=82,125`、`cpu=11,597`、`max=27,875 µs draw`）。`Swap` 线程 CPU 均值仅 0.425 / 0.483 / 0.457 ms（树屋/普通户外/高绘制量），首列表重叠 95%–97% 落在 `ov_swap`；普通户外 `g3_late/pend/done=119/39/4`（`l5_done` 36.16/33.62/33.31 ms）；`wait_`/`arbiter_` 平均 `dispatch` 2,203.6 / 1,216.5 µs（慢唤醒 66.7%/50.9%，峰值 17,000/29,875 µs）；`vbo_check_us` 1.75/1.88 ms 占 `attr_us` 54%–55%。详见 [D86](decisions.md)。本次仅归档数据与更新文档。

## 2026-12-13 0.4.44 构建与桌面验证

- 依 [D87](decisions.md) 清理 `0.4.43` 重埋点至精简 171 列，并在 `pica_cmd.cpp`/`gpu.h` 实现单遍浮常解码与惰性 GS 镜像（`runtime/symbian.toml` 升至 `0.4.44`，保持 60 Hz VBlank、帧缓冲依赖、完成中断、Thumb ABI 与 D84 挂机键不变）。`tests/pica_test.cpp` 新增 `FastUniformsTest()` 逐位核对 `fast=0/1` 9 类场景完全一致，`tests/perf_test.cpp` 覆盖 171 列与 `01101001` 正交切换，全套 `pytest -q tests` **65 passed**（26.82s，`-Wall -Werror` 零告警）。
- `scripts/phone_build.sh "$PHONE/full0444"` 构建并签名成功；`arm-none-eabi-objdump` 验证 `FastUniformBurst` 体内无任何 `bl` 与 `vldr`/`vstr`/`vmov` 指令。保留 `Downloads/OoT3D-0.4.42.sisx`（1,026,328 B）与 `OoT3D-0.4.43.sisx`（1,039,472 B）未动，交付 `~/Downloads/OoT3D-0.4.44.sisx`（1,032,612 B，SHA-256 `59a8ab316519d3c4fe7d707ae109a6424dba267e2e1e9b172dc8b6e570643d24`）与产物 `cmp` 一致；`oot3d.exe`（1,029,584 B，SHA-256 `dd8711e5845d7b48126fe95388bbe7dc78f9ed5e90a67547ab0065af989021bd`）通过 128 MiB 堆核验，`tools/phone_sis.py --verify-only` 三项目标（Symbian^3、Symbian Belle、Nokia 808 PureView）通过。
- Mac 桌面 Qt EKA2L1（RM-807、Dynarmic、端口 18767、`perf_log=1`、`show_fps=2`）安装 EXE 并 `cmp` 一致，跑通标题、选档、树屋（`in.png` / `inside.csv` 68 行）、出门触发莎莉亚对话后上树屋平台（`out.png`）、唤出精灵（`fairy.png`）与平台移动（`move.png` / `move.csv` 307 行、累计 73 程序）并干净退出。`$PHONE/full0444/check.py` 对 `inside.csv` 与 `move.csv` 171 列恒等式及 `01101001` 切换校验全部通过；`desktop.log`（419 行）零 `panic`/`access violation`/`MISSED_RELOC`/`FATAL`/`GL_ERROR`/`GPU queue full`/`perf write error`；三份存档 SHA-256 不变（`save00.bin` `f858171c...`、`save01.bin` `05861d2c...`、`system.dat` `50a1e1f8...`）。
- `$PHONE/full0444/ab.py` 对 `move.csv` 桌面结果：树屋 106 窗 2,024 帧 `18.55 FPS`、`uvec=1,240.4/f`、`mvec=1,240.4/f`（`fast=0/1` 对应 `18.34/18.75 FPS`、`cmd=2.45/2.26 ms`、`dt1 parse+cb=1.37/1.17 ms`）；普通户外 47 窗 948 帧 `19.68 FPS`、`uvec=2,185.2/f`、`mvec=2,185.2/f`（`fast=0/1` 对应 `19.49/19.87 FPS`、`cmd=3.58/3.37 ms`、`dt1 parse+cb=1.85/1.64 ms`）；高绘制量 21 窗 445 帧 `20.68 FPS`、`uvec=2,332.4/f`、`mvec=2,332.4/f`（`fast=0/1` 对应 `20.81/20.54 FPS`、`cmd=3.61/3.44 ms`、`dt1 parse+cb=1.97/1.70 ms`）。真机收益待用户安装 `Downloads/OoT3D-0.4.44.sisx` 实采。

## 2026-12-13 0.4.44 真机采样与村内走动分析

- `Downloads/perf (8).csv` 151 窗 171 列，SHA-256 `2dbd6a8b7679fb4bc369511e4c678ea8f6a5b4825af88af6827473da3ad98b64`，与归档 `$PHONE/full0444/phone.csv` `cmp` 一致，`$PHONE/full0444/check.py` 全部恒等式通过。`$PHONE/full0438/history.py` 口径：树屋 17 窗 516 帧 29.89、普通户外 27 窗 763 帧 27.69（`cmd` 18.78 ms、`gap3` 16.8%、`g4=0`）、高绘制量 10 窗 262 帧 25.51 FPS（`g4=0`）。全程 `gs_draws=0`、浮点常量 100% 镜像，正常聚焦平台 `long_l2_n=0`，仅末窗 `t=168.2 s`（第 150 行）复现 `focus_lost_n=1, unfocused=1`（4 次 `long_l2`，均墙钟 `47.16` / CPU `14.63 ms`）。
- `$PHONE/full0444/ab.py` 与村内 OLS 对照：`fast_uniforms=1` 在各场景均稳定降 CPU——树屋 `l2_cpu 5.18 → 4.93 ms`（`dt1 parse+cb 3.63 → 3.16 ms`）；普通户外 `l2_cpu 10.41 → 10.08 ms`（`dt1 parse+cb 5.52 → 4.86 ms`，`dt0` 为 `26.70 → 28.88 FPS`、`cmd 18.95 → 17.84 ms`、`gap3 24.5% → 8.1%`）；高绘制量 `23.50 → 26.86 FPS`（`dt0` `23.45 → 27.87 FPS`、`gap3 56.2% → 14.9%`）、`l2_cpu 10.90 → 10.42 ms`；村内 43 净窗按负载与 `dt` 回归（$R^2=0.9920$）净省 `l2_cpu 0.529 ± 0.046 ms/f`、`gpu_cpu 0.573 ± 0.081 ms/f`（合并平台 80 窗 `-0.425` / `-0.520 ms/f`）。
- 下平台进村走动（`t=114–167 s`，第 97–149 行）首次编译 13 个新程序（`68 → 81`）、18 次纹理上传；第 125 行后无编译。43 净窗（944 帧）均 `110.0 draws/f`、`32,188 verts/f`、21.55 FPS（`list5 36.32 ms`、`g3 74.5%`、`g4=13`）：按绘制量分轻（`<105`，15 窗 24.40 FPS）、中（`105–120`，16 窗 20.21 FPS）、重（`>=120`，12 窗 `129.4 draws/f`、`skin_draws 42.9/f`、`19.79 FPS`、`gpu+guest CPU 28.48 ms/f`）。10 个含 `long_l2` 净窗中 6 窗（`60.8–67.1 KB`）与 VBO 8 帧淘汰重复上传重合，另有约 85% 非 EBO 索引做 `IndexSnapshot` 无效双流全比对、`l2_periodic` 达 `90.7 KB/f` 及重段 `129.4 draws/f` 超过 `gProgramHashes[128]` 容量等问题。详见 [D88](decisions.md)。本次仅归档数据与更新文档。

## 2026-12-14 0.4.45 构建、桌面验证与真机实测

- **构建与单测**：固化 `FastUniformBurst`、实现 `fast_index_check`（`01101001` 正交对照）+ ARMv6 SIMD `MaxIndexFast`/零栈溢出 32 字节 `MatchesFast` + EBO 候选提升，并扩容 VBO/EBO 缓存至 `8 MiB / 2 MiB / 180` 帧（128 MiB 堆内）。`pytest -q tests` 65 项通过（`-Wall -Werror`）；ARM 反汇编确认 `FastUniformBurst` 零 `bl`/VFP、`MatchesFast` 循环零栈溢出。打包输出 `$PHONE/full0445/oot3d.exe`（`1,031,504` B，SHA-256 `b1e17c1078432140f7a8c124344b957c8a710d695d17618f55b78a2e71703b64`）及 `OoT3D-0.4.45.sisx`（`1,034,532` B，SHA-256 `1750728bae7308ec304848f1b51957e0b35f0b4e7d43708c097633d15728d5f3`，同步至 `~/Downloads/`，`phone_sis.py --verify-only` 三目标通过）。
- **桌面 Qt EKA2L1 验证**：运行 `0xE56EBA06` 覆盖室内与户外平台、唤出娜薇及移动长跑 29,989 窗（归档 `$PHONE/full0445/move.csv`、`desktop.log`、`{in,out,fairy,move}.png`）：日志 0 报错、画面正常、存档三文件 SHA-256 不变（`f858171c...` / `05861d2c...` / `50a1e1f8...`）；`ab.py` 显示 `fast=1` 室内 `icmp 11.3K → 0.0K`、户外 `27.7K → 4.4K` 且 `ebo=4.4K` 一致、`dt1 attr 0.59 → 0.50 ms`；除第 10131 窗（`t=10,445 s`）偶发 1 次旧有 `gap3_l2_uniform_us` 无符号下溢外，其余 29,988 窗与新增列 169–171 恒等式全通。
- **808 真机实测（`Downloads/perf (9).csv` → `$PHONE/full0445/phone.csv`，160 窗 171 列，SHA-256 `a2b79ba387e88c6e547bd725b3572b1d9438d9bcaf4b9b8512d1661ca817008b`）**：
  - `$PHONE/full0445/check.py` 160/160 全部恒等式通过。`$PHONE/full0438/history.py` 全场景创纪录：树屋 11 窗 336 帧 **30.01 FPS**（`g3 0.9%`、`g4=0`）、普通户外 34 窗 1,001 帧 **29.00 FPS**（`cmd 17.78 ms`、`l2_cpu 9.90 ms`、`g3 6.9%`、`g4=0`、`ll2=0`）、高绘制量 8 窗 226 帧 **27.85 FPS**（`dt0,fast=1` 达 **29.04 FPS**，`g4=0`、`ll2=0`）。
  - `$PHONE/full0445/ab.py` 证实 `fast_index_check=1` 全场景降 CPU：户外 `icmp 27.9K → 4.4K`（`-84.2%`，`ebo 4.4K` 一致）、`dt1 attr 2.91 → 2.62 ms`、`l2_cpu 10.04 → 9.77 ms`；村内 `icmp 25.8K → 3.5K`、`g3 54.1% → 48.5%`、满频 `dt1 attr 3.43 → 3.04 ms`。纳入 `probe_cpu_us` 的 OLS 回归显示村内（56 窗，$R^2=0.8338$）净省 `l2_cpu 0.481 ± 0.130 ms/f` / `gpu_cpu 0.533 ± 0.154 ms/f`（合并 99 窗 `-0.314` / `-0.307 ms/f`）。
  - 村内 56 净窗（`1,362` 帧）VBO 扩容将 `long_l2` 由 `0.4.44` 的 11 次压降至 `3` 次（`g4` `13 → 4`、仅 1 窗 `60.8 KB` 上传）；`probe_cpu_us` 同时标出第 127–135 窗（`t=144.9–153.2 s`）发生 DVFS 降频（`183 → 213–244 µs`，村内帧率由满频 43 窗 **24.81 FPS** 降至 13 窗 **20.38 FPS**）。末窗 `t=178.0 s` 正常切任务管理器退出复现 `focus_lost_n=1`。详见 [D89](decisions.md)。

## 2026-12-14 0.4.46 稳定纹理与顶点复查对照

- 见 [D90](decisions.md)。`pytest -q tests` 65 项通过，覆盖跨窗口缩短周期、页变化、绘制间断、帧回绕与索引参考比对。`scripts/phone_build.sh "$PHONE/full0446"` 输出 EXE（SHA-256 `b02e88218877a994ac2d08ed78ea4303ac62827cd0fc55bcc2714101f9dc4f60`）与 SISX（`84d67c59f95885e64b1ecc570deed29791708532a83b76cda0a6d6117376743e`）。
- Mac 桌面 Qt EKA2L1，证据在 `$PHONE/full0446/{move.csv,desktop.log,in.png,out.png,fairy.png,move.png}`。树屋出门、平台、唤出娜薇、移动可见，未见 panic、访问异常、遗漏重定位、GL 或队列错误。三份存档哈希不变。`check.py` 通过 95 窗 171 列，`ab.py` 按绘制数与顶点数筛选无编译、无纹理上传且聚焦的窗口。
- 8→16 帧组，纹理哈希与 VBO 比对合计（KiB/帧）树屋 76.7→36.4（14/15 窗），普通户外 120.1→61.0（7/6 窗），高绘制量 122.1→58.8（4/2 窗）。普通户外连续同模式的第二窗各 2 窗，周期复查 74.7→37.5，总量 111.0→61.2。切换时会补查，分组统计同时看 `steady`。户外全部匹配窗 L2 CPU 2.14→2.01 ms，树屋 1.20→1.20，高绘制量 2.16→2.30。模拟器样本不足以证明稳定提帧，待 808 验证。
- 第二轮临时 `cache_mode=2`，树屋到户外、移动与唤出娜薇，`full0446/audit/audit.csv` 92 窗通过，`audit/desktop.log` 无缓存复用失配、panic、访问异常、遗漏重定位或 GL 错误。已关闭测试应用，恢复桌面采样配置，核对三份存档未变。SISX 通过 `phone_sis.py --verify-only` 的 Symbian^3、Belle、808 目标检查，已逐字节核对 Downloads 副本。

## 2026-12-14 0.4.46 真机对照

- `Downloads/perf (10).csv` 归档到 `$PHONE/full0446/phone.csv`，SHA-256 `9c9b1395c9bb016b6b076f5398b4561477d925b7388b84721a26d8a1def11c2d`。同目录 `check.py` 通过 134 窗 171 列，按 `ab.py` 标准负载筛选（与 check.py 额外筛选不同），`detail.py` 分层。窗口编号从 0 开始，末窗 133 失焦。
- 树屋 30.01 FPS，普通户外 28 窗 839 帧 29.46 FPS，8→16 帧组 29.21→29.68，三周期 5.43%→2.21%，均无四周期以上帧。校验总量 118.65→60.03 KiB/帧，L2 CPU 9.73→9.31 ms，两种 draw_timing 下都下降。只看连续同模式第二窗各 4 窗，L2 CPU 9.52→9.12 ms。高绘制量 7 窗 27.03 FPS。第 86 窗两次长 L2 合计墙钟 98.875 ms、线程 CPU 21.82 ms，无编译、上传或文件读取，无法归因于具体等待源。
- 第 99–132 窗村内候选 20.78 FPS。5 个编译窗合计 10 次编译 699.5 ms，含 9/10 次长 L2。排除编译和纹理上传后 28 窗 617 帧 21.53 FPS，8→16 帧组校验 127.21→62.66 KiB/帧，21.49→21.56 FPS，探针均值分别 216/206 µs，不宜直接推断因果。464 个三周期帧中，435 个从上一呈现请求到第 5 列表完成回调返回超过 33,334 µs（按 gList5Done 更正，原记录误写为提交）。按实际 VBlank 顺序，426 个未在第二次刷新处理前提交第 5 列表，461 个未在此前触发第 5 列表完成通知。三周期与其余帧相比，提交均值 37.27 vs 32.19 ms，前缀中第二列表占 20.36 vs 16.63 ms，首列表启动前 14.50 vs 13.05 ms（其中与 swap 重叠 13.38 vs 11.78 ms）。第 5 列表提交后排队仅 0.70 vs 0.53 ms。优先查第二列表与前帧呈现重叠，冷编译另计。

## 2026-12-14 0.4.46 渲染建议复核

- 再次比对 Downloads 原件与归档，`check.py` 134 窗通过。新增私有分析脚本 `$PHONE/full0446/review.py`，核对第五列表提交、完成及回调时点，已更正前一条记录。分组计数、第二列表分项和后续实验见 [性能回顾](performance-808.md#0446-渲染优化建议复核)。只复核已有样本和实现，未更改 runtime，未产生新真机样本。

## 2026-12-14 0.4.49 第二列表离屏 Benchmark

- 0.4.47 自动阈值在标题触发，58 Draw，五轮完成。0.4.48 手动抓到森林 202 Draw，回放报 trace read mismatch 0x1310。发现 DSP 线程也走 PhysicalPointer，0.4.49 让 DSP 和目标地址只做原始范围转换，不碰 GPU 线程快照。
- `pytest -q tests` 65 项通过。桌面 Qt EKA2L1 进树屋到科奇里森林，触摸左上，捕获 192 Draw、274 次 Uniform、623 次属性、81 次程序绑定。五组各 8 样本全通，正常退出，无 panic、遗漏重定位、访问异常或 GL 错误，三份存档 SHA-256 未变。证据 `$PHONE/full0449/{desktop.csv,desktop.log,in.png,out.png,check.py}`。回放首尾均为 192 Draw、272 次 Uniform、690 次属性、81 次程序绑定。测量边界与真实列表不同，不推算手机 FPS。
- `scripts/phone_build.sh` + `phone_sis.py --verify-only` 三目标验证通过。Downloads/OoT3D-Bench-0.4.49/ 含 SISX（SHA-256 `86f28ea8d0ca93a9bee0b36840b314788ead8e495fe946ed16dd17464830094b`）、config.ini、README.txt。真机待验。

## 2026-12-14 0.4.49 首份真机第二列表回放

- 用户附件 gpu_bench.csv 已逐字节比对归档 `$PHONE/full0449/phone.csv`（SHA-256 `907e34f42e19e73b226b8f4acb99839fa9f3167d597cfb569461012a2f0df1f9`），同目录 `check.py`、`summary.py` 通过。采集地点未记录，命令 154352 B、资源 789712 B。真实列表 99 Draw、129 Uniform、62 纹理绑定、310 属性、47 启停、44 程序、104 缓冲绑定，0 FBO 切换和上传。回放属性 332、启停 57、缓冲绑定 111、FBO 和上传各 1。非 parse 各组除预期 Draw 差异外计数一致。
- 每组 8 次，均值按提交 / glFinish / 总墙钟 / 渲染线程 CPU（ms）列出。full 17.375 / 10.453 / 27.828 / 11.738，repeat 16.297 / 11.000 / 27.297 / 11.642。合并正常基线 16.836 / 10.727 / 27.563 / 11.690。small 17.250 / 9.625 / 26.875 / 11.700，no_draw 11.875 / 1.750 / 13.625 / 7.942，parse 2.500 / 0 / 2.500 / 2.323。
- 半宽高视口仅差 0.688 ms，接近首尾漂移 0.531 ms。no_draw 省约 3.75 ms 线程 CPU 和 13.94 ms 墙钟，含驱动、异步执行及等待。no_draw 比 parse 多约 5.62 ms 线程 CPU，含状态和资源准备、驱动调用及同步。下一步建议同列表保留 Draw 数缩减顶点量对照，并统计相邻绘制的兼容性，区分顶点与批次固定成本。不从本样本外推全程帧率。

## 2026-12-14 0.4.50 固定绘制次数的离屏对照

- pytest -q tests 通过 65 项，SISX 构建与 verify-only 通过。Downloads/OoT3D-Bench-0.4.50 与构建目录逐文件 cmp 一致。
- 桌面 EKA2L1 从第一槽进入森林，手动触发后自动退出，未见 panic、access violation、MISSED_RELOC 或 GL 错误。三槽校验未变，配置已恢复。证据在 $PHONE/full0450/ 的 in.png、out.png、desktop.log、desktop.csv、check.py、tests.log、build.log。
- 13 组各预热 3 次、计时 8 次，CSV 校验通过（106 行、19 列）。full/half/quarter/tiny 均 120 Draw、147 Uniform、421 属性调用，提交顶点数含重复索引依次为 30007/15012/7573/360。相邻同程序 63 对，跟踪状态完全不变 0 对。
- 两端 no_draw 均为 147/421，no_uniform、no_attrib、neither 分别为 0/421、147/0、0/0。保留 CPU 准备和其他 GLES 调用。仅回放第二列表，无 Swap，等待 808 数据。

## 2026-12-14 0.4.50 真机第二列表

- $PHONE/full0450/phone.csv 经同目录 check.py 校验通过，91 Draw、29956 项、120 Uniform、312 属性，52 对相邻同程序、0 对跟踪状态不变。
- submit + finish 中位数 ms，full 34.5、repeat 27、half 26.5、quarter 35、tiny 27.5、clip 25、small 25.125。full 最后两轮分别 21+67、180+18，线程 CPU 仅 11.505、12.604。顺序分组存在明显漂移，未能分离驱动阻塞与线程调度。
- 线程 CPU 中位数 ms，repeat 11.26、tiny 9.35、parse 2.11、no_draw 首尾 7.34/7.42、no_uniform 6.68、no_attrib 7.08、neither 6.26。下轮优先交错完整基线与减 Draw 组，分段记录 CPU 和墙钟，省略 Draw 时保持前置状态提交。离屏结果不能推算游戏 FPS。

## 2026-12-14 0.4.51 交错 GPU Benchmark

- D93。执行 `scripts/phone_build.sh "$PHONE/full0451"`，128 MiB 堆，`tools/phone_sis.py --verify-only` 通过 Symbian^3、Belle、Nokia 808 目标核验。EXE SHA-256 为 51974ccda57d9f1b0595321b4c6c9590a24067f5f8aa00a3b20b0f9383ff88dc，SISX 为 a5500be3f1dcf6abf32d3a52b6337df866d8c75409b59df0a266324946bb86cf。~/Downloads/OoT3D-Bench-0.4.51/ 三文件与构建目录 cmp 一致。配置与 0.4.50 一致。`pytest -q tests` 73 项通过。
- 使用 Mac 本机源码构建的桌面 Qt EKA2L1（RM-807，18767），第一槽树屋进森林，左上角触发后正常退出。证据在 $PHONE/full0451/ 的 in.png、out.png、desktop.log、desktop.csv、summary.txt。执行 `tools/gpu_bench.py "$PHONE/full0451/desktop.csv"`，158 行 37 列通过。170 个候选、36883 项，保留 127–128、85、42–43、0 次绘制，tiny 为 170 次共 510 项。全部 156 次回放 Uniform/纹理/属性/启停/程序/缓冲/FBO/上传为 225/88/561/94/71/165/1/1，四轮覆盖和计时一致性通过。
- 第二次临时设 gpu_bench_legacy=1，树屋 27 Draw、13 组 104 次，legacy.csv 经 full0450/check.py 校验通过。两次会话均自动结束，未见 panic、access violation、MISSED_RELOC、运行时 GL 错误或回放失配。首轮 runtime start 前模拟器有一次 Invalid bitmap handle，启动后缺省 C 盘配置及未建第三槽的文件探测报不存在。已恢复桌面原配置，三份存档文件 SHA-256 校验不变，退出本次桌面实例。尚待 808 实测。

## 2026-12-14 0.4.51 真机交错回放

- `~/Downloads/gpu_bench.csv` 与 `$PHONE/full0451/phone.csv` 逐字节一致，SHA-256 为 58e327f10b3d7df42815ca69a7a1f0b9d8b3b8ba3b241c832a86e2bd6bf60ea6。`tools/gpu_bench.py "$PHONE/full0451/phone.csv"` 校验通过，158 行、37 列。结果见同目录 phone-summary.txt 和 drift-summary.txt。第二列表 96 次绘制、29,922 个提交项，54 对相邻同程序，跟踪状态完全相同 0 对。没有可据此直接合批的证据。
- 84 个 full 中位数为墙钟 30 ms，提交 20 ms，尾部等待 10 ms，渲染线程 CPU 13.581 ms，客体线程 CPU 1.404 ms。两侧基线绝对差中位数 1 ms，最大 7 ms。所有计时样本最长 36 ms，本次未见 0.4.50 的 88/198 ms 尖峰。profile 内 glDraw 墙钟/CPU 中位数为 5.000/3.889 ms，含计时开销。
- 由相邻 full 均值减测试组，结果逐列取中位数。tiny 同时减少了覆盖和几何工作，no_draw 保留状态提交。各差值不可相加，也不等于实际游戏提速。

| 对照 | Draw 次数 | 墙钟 ms | 节省墙钟 ms | 节省渲染线程 CPU ms | 同时快于两侧 |
| --- | ---: | ---: | ---: | ---: | ---: |
| draw75 | 72 | 28.0 | 3.25 | 0.794 | 9/12 |
| draw50 | 48 | 23.5 | 5.75 | 1.877 | 12/12 |
| draw25 | 24 | 19.0 | 8.75 | 2.945 | 12/12 |
| tiny | 96 | 24.0 | 6.00 | 2.114 | 12/12 |
| no_draw | 0 | 14.5 | 14.75 | 4.226 | 12/12 |

- 前四轮与后八轮 full 中位数分别为 26 → 31 ms，提交 16 → 21 ms，尾等 10.5 → 10 ms，线程 CPU 11.414 → 13.779 ms，固定算术探针 183 → 244 µs。与 CPU 变慢一致，不能据此确认频率、温度、特定系统调用或排队原因。两段 draw50 均省约 5.8 ms，tiny 分别省 4.5/6.75 ms。

## 2026-12-14 0.4.52 顶点与索引缓存对照

- D94。证据在 `$PHONE/full0452/`。旧路径临时布局探针 `probe/layout.py` 和 `probe/desktop.log` 统计森林木平台 75 次绘制，纯客户端、混合源、EBO 各为 47/25/3 次，各有 3,242/24,399/2,250 项。`first/` 的 5 位置草案在编号 9+15k 的 8 次停顿均撞上 base，交付版已改用 13 个位置。
- `pixel/` 为临时桌面验证，第一轮前五个位置对比当前 240×400 RGBA 颜色缓冲，base、packed、base、indexed、base 与首张相差均为 0 像素。每张各有 95,999 个像素与首像素不同。仅代表本次回放，不能证明全场景或 808 图形一致。交付包已撤下探针和 glReadPixels，未分发探针包。
- `scripts/phone_build.sh "$PHONE/full0452"` 与 `tools/phone_sis.py --verify-only` 通过，128 MiB、Symbian^3/Belle/808。EXE SHA-256 为 eb974096720696142bcf55e9033e53b2d2e876f1e445f166ad0bc62ea22af6b7，SISX 为 399366ec1270e1cfbb16a4bec064b0d816adfb0dce3edb096af002cda7cd0fd3。Downloads/OoT3D-Bench-0.4.52 下 SISX、config.ini、README.txt 与构建目录逐文件 cmp 相同，配置可沿用 0.4.51。`pytest -q tests` 80 项通过。主机额外以 clang++ -O2 ASan/UBSan 测连续 1–1025 字节、四种对齐、逐字节翻转的 MatchesFast，见 check_bounds.cpp、bounds.log。
- 本机源码构建的 Qt EKA2L1（RM-807、18767）从第一槽进森林，见 in.png、out.png、desktop.log、perf.csv、desktop.csv、summary.txt。相同 EXE 再用 `packed_streams=0`、`gpu_bench_legacy=2` 重跑，见 baseline/。均为 67 Draw、29,775 项的第二列表。末三窗游戏实跑默认 19,020 项 EBO/帧，关闭后为 2,250 项（38,040 / 4,500 B），均无 VBO 重传。各自桌面均约 30 FPS，实际游戏窗口绘制量略不同。
- `tools/gpu_bench.py` 校验默认 106 行及旧顺序 158 行通过，均 41 列。默认回放 104 次，三组均为 94 Uniform、54 纹理、273 属性、73 启停、38 程序。base/packed/indexed 使用 0/30,108/30,108 字节新增流，EBO 从 5 次 2,634 项增加至 13 次 19,404 项，缓冲绑定 99/101/117，索引比对 5,268/5,268/38,808 B。两变体相对基线配对墙钟中位数多 0.072/0.027 ms，线程 CPU 多 0.055/0.057 ms，基线差中位 0.142 ms，桌面尚无稳定收益。15 次间隔停顿仍见于 base 与 packed。桌面驱动和 808 不同，待真机复测。
- 均正常退出，未见 panic、access violation、MISSED_RELOC、GL 错误、缓存审计告警或回放失配。模拟器仍有 C 盘配置和第三槽不存在的文件探测及窗口服务告警。三份存档 SHA-256 未变，恢复原桌面配置，已退出本轮桌面实例。

## 2026-12-14 0.4.52 真机第二列表和连续帧

- 最新 Downloads/gpu_bench (1).csv 和 perf (11).csv 分别归档至 `$PHONE/full0452/phone.csv` 和 `phone-perf.csv`。SHA-256 分别为 f77f27df6312f49a281ff22fc85b549c00927eb7099bfbdcc233651cfeed3a42 和 028a91aa9551dc97ee417f6921d354f02e61274e74a92f7e1700c1aaf246dca4。离屏 capture 18,780 个 EBO 项对应末六窗每帧 37,560 B。文件无共同会话 ID，按时间和覆盖推定同次。仓库 `tools/gpu_bench.py` 通过 106 行 41 列校验，同目录 `python3 check.py phone-perf.csv` 通过 111 窗 171 列计数恒等式，分段见 details.py、phone-details.txt。全程 draw_timing=1、long_recheck=0。
- 86 Draw、30,808 项。104 次计时均为 119 次 Uniform、312 次属性设置、44 次相邻同程序、零次所有已计状态不变。base 中位 28 ms，提交 17、尾部 11，渲染线程 CPU 11.643 ms。packed/indexed 各 27 ms，对两侧均值配对分别节省 0.50/1.00 ms、CPU 0.229/0.412 ms。indexed 墙钟 18/24 胜两侧均值、9/24 同时胜两侧，CPU 23/24，提交 CPU 24/24。对 packed 的增量中位省 0.125 ms、CPU 0.252 ms。基线两侧差中位 2 ms、最大 7 ms，最慢回放 32 ms。EBO 由 4 次 2,121 项升至 13 次 19,164 项，索引核对 4,242 → 38,328 B，顶点和纹理核对中位 81,168 → 111,276 B，缓冲绑定 116 → 136。保留 D94 默认配置。
- 以数据行为 1 起始。普通户外 375 帧 28.56 FPS，三周期 10.1%。村内候选第 67–111 窗剔除编译、普通纹理上传窗剩 885 帧 24.17 FPS，三周期 47.1%。第 83–92 窗与 106–111 窗均无编译或纹理、顶点、索引上传，程序键哈希命中 100%。两段分属不同视角和负载，不能直接归因于一项改动。

| 指标 | 83–92 | 106–111 |
|---|---:|---:|
| 帧数 / FPS | 287 / 28.46 | 122 / 20.01 |
| Draw / 提交项每帧 | 106 / 31,334 | 95 / 31,752 |
| 三周期 / 列表五在 33.334 ms 内完成 | 31 / 265 | 122 / 0 |
| 距上一请求列表五完成 ms | 30.71 | 41.26 |
| 首列表排队 / 与前次呈现重叠 ms | 10.88 / 10.38 | 15.60 / 14.81 |
| Swap / 第五列表后等待 ms | 10.33 / 4.31 | 14.77 / 8.57 |
| 第二列表墙钟 / 线程 CPU ms | 16.59 / 11.50 | 21.82 / 13.19 |
| 渲染 / 客体线程 CPU ms 每帧（估） | 14.37 / 9.03 | 16.58 / 10.50 |
| 算术探针中位 µs / 混音墙钟 µs 每块 | 183 / 143 | 244 / 555 |
| SVC 每秒 | 2,209 | 1,755 |

末段所有帧连列表五提交也错过第二个 VBlank。队列重叠包含前一帧 Swap，不可相加。混音墙钟包括调度。DSP 抽样每 100 个 tick 更新，窗口加权 CPU 约 10.9% → 18.5%。粗按当时每帧 CPU 消耗与每秒音频负载外推，30 FPS 需单核约 81% → 100%，尚未计系统和其他线程，且不代表实际 CPU 占用。离屏阶段 101/104 个探针在 183–184 µs，不能用回放估算末段实跑。日志没有时钟频率、温度或 GPU 硬件计时。

## 2026-12-14 0.4.53 提前提交与覆盖混合的桌面验证

- 方案见 [D95](decisions.md)。`scripts/phone_build.sh "$PHONE/full0453"` 和 `tools/phone_sis.py --verify-only` 通过，128 MiB，Symbian^3/Belle/Nokia 808。EXE SHA-256 为 b4ecb0bc24186e6ca807e8c9049a38dc08ef9a55db350ae4bc59f3bafc00c4f8，SISX 为 9084d39f3f1e1884ba96ef1df08a48e1a75c61d7a0436bff5d8baa2212862cf8。Downloads/OoT3D-Bench-0.4.53 下安装包、README.txt 与 config.ini 逐文件 cmp 通过，可沿用 0.4.52 配置。`pytest -q tests` 100 项通过。用新版工具复验 0.4.51 和 0.4.52 真机回放通过。
- 本机 Qt EKA2L1（RM-807、18767）用第一槽进森林平台两次。临时桌面探针见 `$PHONE/full0453/pixel/`，首轮前五次回放 240×400 RGBA 缓冲与首张均相差 0 像素，每张有 95,999 像素与首像素不同。已撤下探针及 glReadPixels，重编交付包。只验证这个场景。
- 交付版同目录 in.png、out.png、desktop.log、perf.csv、desktop.csv、summary.txt、flush.txt。84 窗 177 列，check.py、`tools/flush_bench.py "$PHONE/full0453/perf.csv" --start 61` 通过。最后 24 窗共 732 帧，关 365 帧、合格 363、调用 0，开 367 帧、合格 366、调用 366。各 30.01 FPS，未见三周期帧。4 组满足条件，开减关中位数为 Swap −0.031 ms、首列表排队 −0.057 ms、第五列表完成 −0.171 ms，新增调用每帧 0.008 ms，桌面已达帧率上限。
- `tools/gpu_bench.py "$PHONE/full0453/desktop.csv"` 校验 106 行 44 列。67 Draw、29,775 项，44 次允许直写，混合设置 40 → 28，启停总数 73 → 78。配对中位省墙钟 0.096 ms、线程 CPU 0.015 ms，31/48 快于两侧均值、13/48 同时胜两侧，基线差中位 0.246 ms。保留两项实验等待 808，不据此启用日常默认。
- 两次均正常退出，无 panic、access violation、MISSED_RELOC、GL 错误、缓存告警和回放失配。模拟器保留 C 盘配置、第三槽探测及窗口服务等告警。三份存档 SHA-256 未变，已恢复原配置并退出本轮桌面实例。待收 808 本次两份日志。

## 2026-12-14 0.4.53 真机连续帧与回放

- 最新 Downloads 的 perf (12).csv 和 gpu_bench (2).csv 已归档到 `$PHONE/full0453/phone-perf.csv`、`phone.csv`，SHA-256 依次为 f5944d3a7f803b64b4b88726364c7028e7c45fd8c94a0e2e023bf8fb9665739b、40a0af0320f4adbf69a36033c8af1663ec182f3fcdc3f1e83cb6e0a6bb7fb23b。check.py、tools/flush_bench.py、tools/gpu_bench.py 通过，见 phone-details.txt、phone-flush.txt、phone-summary.txt、overview.txt。实跑 144 窗 177 列，回放含表头 106 行 44 列。时间、字段和末段 EBO 用量一致，无唯一会话 ID。
- 树屋 331 帧 29.49 FPS，普通户外 193 帧 26.99 FPS，未采到标准高绘制量。91–106 窗约 104 Draw，442 帧 27.06 FPS。全程只 93–96 窗满足 D95 严格四窗配对，关到开 26.11 → 27.32 FPS，第五列表 −0.408 ms，Swap +0.319 ms，单组无法确认收益。
- 122–142 窗 429 帧，127.1 Draw、35,123 项/帧，均为三周期，无编译、纹理或 VBO/EBO 上传。开关分段描述，关 203 帧、开 226 帧均 20.01 FPS。首列表排队 13.24 → 13.07 ms，Swap 12.62 → 12.77 ms，第五列表完成 37.96 → 38.07 ms，glFlush 平均 0.142 ms。整体第五列表 38.02 ms，0/429 赶上 33.334 ms，平均晚 4.69 ms。11.79 ms 等待在错过刷新之后。首列表排队 13.15 ms 中 12.68 ms 与上一帧呈现重叠，不能再加 Swap。第二列表墙钟 21.89 ms、线程 CPU 13.91 ms，属性 4.70、Draw 4.75、常量 3.86 ms。
- 67–84 窗 255 帧 13.25 FPS，93 帧至少四周期，第二列表均值 34.28/12.36 ms（墙钟/CPU），58 次长列表共 4554.125/818.753 ms。细看 69–74 窗，61 帧 9.07 FPS，无编译、纹理、VBO、EBO 上传和失焦，32 次长列表共 2433.625/433.776 ms。第二列表均值 52.50/13.08 ms，常量阶段 31.19 ms，相近绘制量的 91–106 窗为 3.22 ms。算术探针均为 183 µs，客体 SVC 1064 次/秒，流畅段 2160 次/秒，混音均约 205 块/秒，单块 385 对 142 µs。三条被测线程合计约占 37.4% 对 74.7%，不含系统其余负载。143–144 窗再现 5 次长列表共 376.000/74.616 ms。现有证据无法在驱动等待、线程抢占等原因之间定论。
- 118 Draw 固定回放 33,852 项、173 次 Uniform、457 次属性、55 次程序绑定。捕获 EBO 19,704 项与末段 39,408 B/帧相符。覆盖直写 35 次，混合设置 64 → 52，启停 75 → 80。各自墙钟中位 32 → 33 ms，两侧配对省 0.000 ms，提交慢 0.500、收尾快 0.500、线程 CPU 慢 0.038 ms，23/48 胜均值、10/48 同时胜两侧。基线差中位 1.812 ms，最大 76.75 ms。两种模式分别有 110.75/132.75 ms 尖峰，最慢的前 16 Draw 片段墙钟 60.50 ms、线程 CPU 4.029 ms。按 [D96](decisions.md) 撤下两项实验。

## 2026-12-14 0.4.54 短顶点流合并与长帧诊断

- `scripts/phone_build.sh "$PHONE/full0454"` 和 `tools/phone_sis.py --verify-only` 通过，Symbian^3/Belle/Nokia 808。EXE SHA-256 为 034a2fe6c5d787409cf47d3aef88404f0fcb5c07137e345729e418ebb11685ef，SISX 为 296941fd41f1a5358c5c54b81110c3043b7f8ce54a06ac3aac6d06f03ba9ff5d。Downloads/OoT3D-Bench-0.4.54 下 SISX、config.ini 和 README.txt 逐文件 cmp 一致。pytest -q tests 113 项通过，另以 clang++ -O1 ASan/UBSan 跑 pica_test.cpp 通过，见 san/。0.4.51–53 真机回放复验通过，0.4.53 两份工具摘要与旧版逐字节一致。
- 本机 Qt EKA2L1 RM-807 第一槽森林平台三次，临时探针见 `$PHONE/full0454/pixel/` 和 `pixel2/`。两次各五张 240×400 RGBA 与首张相差 0 像素，每张 95,999 像素异于首像素。额外 EBO 解绑削减后合并模式缓冲绑定 166 → 145。已撤下读回探针后重新打包，交付 EXE 无 probe color 字符串。只核对该场景。
- 交付版见同目录 in.png、out.png、desktop.log、perf.csv、group.txt。check.py 校验 93 窗、182 列，`tools/flush_bench.py "$PHONE/full0454/perf.csv" --start 61` 有 7 组匹配，开减关中位第五列表 +0.134 ms，FPS −0.005。61–93 窗关 521 帧、开 489 帧，均 30.01 FPS，均无三周期及更慢帧。EBO 复用 38,040 → 58,380 B/帧，合并每帧 28 Draw、10,170 项、77,848 B。两侧无 VBO/EBO 上传。
- `tools/gpu_bench.py "$PHONE/full0454/desktop.csv"` 通过，见 summary.txt。104 次计时，67 Draw、29,775 项不变。合并覆盖 26 Draw、9,402 项、74,852 B。EBO 13 → 39 Draw、19,404 → 28,806 项，属性调用 273 不变，缓冲绑定 117 → 145，VBO 与纹理核对量中位增加 43,634.5 B。配对墙钟慢 0.089 ms，仅 17/48 胜均值，基线差中位 0.186 ms，桌面本次无可用线程 CPU。未据此启用日常默认。
- 三次均正常退出，无 panic、access violation、MISSED_RELOC、GL 错误、缓存审计或回放失配。模拟器仍有服务结构尺寸告警。三份存档 SHA-256 不变，已恢复配置并退出本轮桌面实例。待 808 两份日志和画面反馈。

## 2026-12-14 引擎级 HLE 方案评估

- 交付[直发 GLES 方案](engine-hle.md)并更新交接、性能回顾和文档索引，见 [D97](decisions.md)。已核对 GSP 提交与呈现边界、第二列表计时、PICA 跨列表状态、GLES 缓存和回放校验。主机 C++20 测得 sizeof(PicaState) 为 65,856 B，118 份为 7,771,008 B，建议共享描述并按变化保存参数。
- 在仓库根运行方案末尾的复算命令，输出存于 `$PHONE/full0454/engine-check.txt`。0.4.53 第 122–142 窗 429 帧和 429 个有效时序样本，首列表前 13.202 ms、第二列表 21.886 ms，提交前各项合计 37.427 ms，另有排队 0.535 ms、执行到回调返回 0.056 ms。总计 16,309,875 µs，与 list5_elapsed_us 完全一致。假设每帧提前 3、4、4.69、5、6 ms，窗均值在预算内的分别为 0、4、9、15、21 窗。此项为算术试算，无法推断逐帧达标率。
- 交叉核对 0.4.52 末六窗 122 帧、95 Draw/帧，第五列表平均 41.257 ms。0.4.53 第 91–106 窗 442 帧 27.06 FPS，有效第五列表 440 份，384 份进入 33.334 ms。方案要求逐帧计数及实跑复核。此次仅更新文档，未实现或测试新渲染路径，未打包。

## 2026-12-14 引擎级 HLE 参考实现与科奇里森林资源复核

- GitHub 插件恢复后核对 noclip.website `2cebac2a` 的 ZSI、ZAR、CMB、CMAB 与渲染流程，TriAevum `55e0c408` 的命令提交、几何缓存和 PICA 渲染契约，以及 zeldaret/oot3d `3a4fc4f9` 支持的版本。固定版本链接及对方案的影响见[设计文档](engine-hle.md)和 [D98](decisions.md)。
- 本机 AQEW 的 `scene` 下有 724 份 ZSI 和 106 份 ZAR。本次只对 `spot04` 做详细检查。复核命令为 `d="$HOME/Developer/oot3d-local/m4-phone-1212/engine-review-1214"` 后执行 `python3 "$d/verify.py" | cmp - "$d/verify.txt"`。本地一次性脚本与输出 SHA-256 前缀为 `eb53837cd552` 和 `d9345c0d6376`。按模型逐项核对图元表、索引范围、位置流边界和纹理数据，索引项按图元计数相加，房间 1 的未引用 2 字节不计入。
- 三个房间共 41 个网格、33,135 个索引项。初筛 18 个、26,076 项，其中 16 个仅绑定一张纹理。房间 0 的 9 个候选中，网格 3、4、7 共 11,907 项。房间 0 另有 9 个 Alpha 测试网格和 3 个混合且受材质动画影响的网格。没有用这些总数推断运行时 Draw 或耗时。未运行新渲染路径，0.4.55 仍为方案。

## 2026-12-14 引擎钩子与渲染路径侦察（桌面）

- 新增三个默认关闭的诊断开关：`cmd_stats=1` 每 300 张列表打印跳转、字节和寄存器写入统计；`dump_list=N` 把第一张至少 N 个 Draw 的列表连同客体堆、线性内存和镜像写到 `E:\oot3d\dump\`（只留在本机受限目录）；`engine_hle=1` 安装引擎钩子并做影子统计。见 [D99](decisions.md)。
- 桌面 Qt EKA2L1（18767）标题与树屋：`cmd_stats` 连续 5×300 张列表 `jumps=0`。树屋每 300 张列表 5.04 MB、2,700 Draw；VS 浮点常量数据（0x2C1）和雾 LUT 数据（0x0E8）写入最多。
- 转储一帧标题列表（77,888 B，3,336 包，45 Draw）到 `~/Developer/oot3d-local/engine-hle/dump1/`：按 48 B 分块，1,476/1,622 块能在堆里找到原样副本。
- `engine_hle=1` 三钩子安装后标题与树屋无报错、画面正常。累计 20,000 次 `draw_elements` 中 19,732 次来自 `0x004AACA0`（每次调用一次绘制），268 次来自 `0x0013A52C` 的 259 次调用，其他来源 0。出口计时：标题 4,000 次绘制，墙钟 6.77 s 内 `0x004AACA0` 累计 58 ms；树屋 14.53 s 内 63 ms（另有 `0x0013A52C` 2.8 ms）。桌面 JIT 下客体逐绘制构造约 15 µs，不能外推到 808。
- `pytest -q tests` 113 项通过。未打包，未上真机，平台和村内尚未用钩子版本走到。

## 2026-12-14 0.4.55 引擎身份与绘制备忘（桌面）

- `engine_hle=2`：`0x004AACA0` 入口钩子写标记，GPU 线程按地址贴身份；无标记的绘制用几何寄存器散列。备忘命中时跳过 `GetTarget`、`GetProgram`。`engine_hle=3` 审计。见 [D100](decisions.md)。
- 路线脚本（标题 → 树屋 → 平台 → 下梯到村子）在 Qt EKA2L1 上跑通。审计模式无中止。`engine_hle=2` 每 3,000 次绘制约 2,690 次命中、55 次未命中、250 次下屏跳过。`engine_hle=0` 树屋正常。截图只留在本机。
- 树屋的预录命令记录：每条 1,104 B，堆中按 0x470 间隔排列。`0x00322644` 上的影子统计中，没有这种尺寸往线性内存的拷贝，回放函数未找到。
- 打包 `$PHONE/full0455/OoT3D-0.4.55.sisx`（SHA-256 `88c1ad05…`），连同 README、`config-off.ini`、`config-on.ini` 放在 `~/Downloads/OoT3D-Engine-0.4.55/`。`pytest -q tests` 通过。未上真机。

## 2026-12-14 撤回绘制备忘；命令流来源诊断（桌面）

- **撤回备忘：** 按用户决定暂缓绘制备忘，代码已从 `renderer.cpp` 撤回，`engine_hle=2` 只剩标记。`pytest -q tests` 113 项通过，构建无告警。0.4.55 包仍是撤回前的版本，默认关闭。
- **GX 拷贝：** `cmd_stats=1` 下，树屋稳定运行时 RequestDma 和 TextureCopy 都是 0。
- **毒化实验：** `cmd_stats=2` 第一版只按起始地址检查，结果在标题画面撞上未被重写的特征值，报 `FATAL PICA command runs past the list detail=0xd00dfeed`。改为按地址范围检查并还原后，树屋每 300 张列表中，被检查的 1,260,720 个字有 8,400 个未被重写（0.67%），分布在 360 段里，每段都短于 256 B。
- **探针：** `engine_hle=4` 下，所有提交块都在线性内存。树屋每 3,000 块里，静态网格 1,196 块（平均 634 B），`draw_shape` 704 块（平均 1,202 B）。
- **逐帧字节相同的比例：** 树屋接近 100%，平台和村子走动时 57–70%，村子站立时 75–84%。静态房间块全程约 99.7–100%，角色块 30–60%。
- **结论与下一步：** 见 [engine-hle.md 第 8 节](engine-hle.md#8-命令流的真实来源2026-12-14桌面诊断) 和 D101。桌面配置已恢复成 `perf_log=1`、`show_fps=2`，存档与备份一致。

## 2026-12-14 回放函数与块级量化（桌面，`engine_hle=3`）

- **回放函数：** `0x0014E3E0`。静态房间网格每个由两部分组成：材质状态块和一条从堆中预录描述符拷贝的记录，记录里包含绘制触发。详见 [engine-hle.md 第 9 节](engine-hle.md#9-回放函数与块级量化2026-12-14桌面-engine_hle3)。
- **覆盖率：** 把“结束”提交和 7 个直接写指针的函数都算作块后，村内约 100% 的列表字节和全部绘制都落在块内。
- **重复度：** 村内走动时，带绘制的块逐字节相同约为 0%，去掉常量数值后结构 100% 相同。相邻静态网格约 58% 共用材质，但几乎每条记录的矩阵常量都不同。
- **游戏内存档：** 按用户建议在村里存档，但 OoT 在科奇里森林读档会回到林克的家，所以不能用。模拟器即时存档包含运行时代码，换了构建就失效。存档已恢复为备份，逐字节一致。桌面配置已恢复。
- **测试：** `pytest -q tests` 113 项通过。

## 2026-12-14 方案评估：翻译缓存与绘制合并都放弃

- 用户先选了方案 1（结构级翻译缓存）。按 808 `gpu_bench` 已有数据估算，命中后净省不到 1 ms，所以没有实现，改做方案 2。理由见 D102。
- 方案 2 先做了可行性诊断：新增 `cmd_stats=3`（`runtime/src/gpu/merge_stats.cpp`，默认关），比较相邻绘制的完整状态。村内走动时，只有约 12% 的相邻对可合并，约 80% 的相邻对纹理不同。即使允许重排，同状态的比例也只有约 28%。合并收益约 1 ms，不实现。详见 [engine-hle.md 第 10 节](engine-hle.md#10-绘制合并的可行性2026-12-14桌面-cmd_stats3)。
- 第 9 节里“58% 相邻记录共用材质”的统计有误，已更正。
- 存档与备份逐字节一致，桌面配置已恢复为 `perf_log=1`、`show_fps=2`。`pytest -q tests` 113 项通过。

## 2026-12-14 0.4.56：Uniform 阶段拆解（待真机）

- **起因：** 808 村内 `perf (12).csv`（83 个窗口）每帧 109 次绘制、57 次程序切换。Uniform 阶段墙钟 5.53 ms，上传 1,553 行，平均每次绘制约 14 行。但 0.4.49 离屏回放中，去掉全部 `glUniform` 调用只省 0.7 ms 线程 CPU。第二列表墙钟 9.33 ms，其中线程 CPU 4.76 ms。推测 Uniform 阶段的墙钟主要来自驱动阻塞、抢占，或在程序切换后的首个 `glUniform` 里做的延迟工作。
- **新增计时：** `perf.csv` 末尾追加 14 列，只在逐绘制计时开启时统计。
  - `uni_cpu_us`：Uniform 阶段的线程 CPU。
  - `uni_switch_n/us/cpu_us`：本次绘制切换了程序时的次数、墙钟和 CPU。
  - `uni_c_*`、`uni_bone_*`、`uni_misc_*`：常量、骨骼和杂项三类 `glUniform` 调用的调用次数、行数和墙钟。
  - `draw_cpu_us`：Draw 阶段的线程 CPU。`draw_switch_us`：切换了程序的绘制在 Draw 阶段的墙钟。
- **桌面（只验证列有数，不代表 808）：** 每窗约 1,800 次绘制、930 次切换。`uniform_us` 6.0–7.0 ms，其中切换绘制占 3.7–4.6 ms，常量 `glUniform4fv` 本身 1.5–2.0 ms。
- **包：** `$PHONE/full0456/OoT3D-0.4.56.sisx`（SHA-256 `43dd33df…52de`），连同 `config.ini`（`perf_log=2`）和 README 放在 `~/Downloads/OoT3D-Uniform-0.4.56/`。`pytest -q tests` 113 项通过。存档与备份一致，桌面配置已恢复。

### 0.4.56 真机结果（`$PHONE/full0456/phone.csv`，用户先跑树屋，再到平台，最后进村内）

各列都是每帧平均值，取各段稳定窗口：

| 场景 | 帧数 | FPS | 绘制 | 程序切换 | Uniform 墙钟 | 其中线程 CPU | 切换绘制占 | 常量 `glUniform4fv` | 骨骼 `glUniform` | Draw 墙钟/CPU |
| --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 树屋（窗 31–54） | 731 | 30.0 | 40.9 | 26.6 | 2.03 ms | 0.77 ms | 1.68 ms | 37.7 次 1.68 ms | 12 次 0.05 ms | 1.85/1.44 ms |
| 平台（窗 61–96） | 956 | 26.0 | 77.7 | 46.3 | 3.56 ms | 1.38 ms | 2.67 ms | 69.7 次 2.97 ms | 22 次 0.07 ms | 3.37/2.55 ms |
| 村内（窗 145–167） | 468 | 19.9 | 119.3 | 55.9 | 4.25 ms | 1.94 ms | 3.33 ms | 97.3 次 3.29 ms | 48 次 0.15 ms | 4.11/3.09 ms |

- **时间集中在程序切换后的第一个常量调用：** 村内切换绘制的 Uniform 阶段每次 59.5 µs，其中 CPU 24.5 µs。不切换的每次 14.6 µs，其中 CPU 9.0 µs。按差值算，每次切换多出约 45 µs 墙钟、约 15 µs CPU，每帧合计约 2.5 ms 墙钟、0.9 ms CPU。
- **耗时与上传量无关：** 骨骼行在同一次绘制里、常量调用之后上传，每次 30 行只要约 3 µs。常量调用平均 15.6 行却要 34 µs。说明驱动在 `glUseProgram` 时只做记录，切换的实际代价落在之后的第一个 `glUniform` 里。
- **Draw 阶段不受切换影响：** 切换的绘制每次 36 µs，不切换的 33 µs。
- **村内整帧：** `cmd` 23.6 ms、`swap` 12.4 ms、`wait` 12.9 ms，总 CPU 占用 65%，CPU 没有跑满。Uniform 阶段墙钟里不属于本线程的约 2.3 ms，可能是在等驱动或 GPU 资源。
- **桌面排序估算（`cmd_stats=4`，村内走动）：** 每帧约 97 次绘制、49 次切换、约 25 个不同程序，约 60% 的绘制是不透明且开启深度写入的。只在同一目标的连续不透明段内按程序稳定排序，切换能从约 49 次降到约 35 次，减少约 28%。按 808 每次约 45 µs 算，只省约 0.7 ms 墙钟。即使把切换降到程序数这个下限，也只省约 1.1 ms。

## 2026-12-15 0.4.57：程序切换基准（待真机）

- 新增 `switch_bench=1`（`runtime/src/gpu/switch_bench.cpp`，默认关）。GPU 线程初始化后，在 64×64 离屏目标上跑合成程序，然后照常进入游戏，结果写入 `E:\oot3d\switch_bench.csv`。
- 合成程序按 0.4.56 桌面实测的游戏程序规模设计：常量 14–31 行（少数 96 行），顶点着色器源码 2.3–5.6 KB，片元着色器 1–1.5 KB。
- 共 14 组，每组 200 次绘制，跑 6 轮，每轮轮换各组顺序，记录 `glUseProgram`、`glUniform`、Draw 的墙钟、`glFinish` 和线程 CPU。
  - 对照：`same`（不切换）、`alt`（两个程序交替）、`alt_nouni`、`alt_1row`。
  - 常量行数：`alt_rows96`、`alt_rows16`。
  - 着色器长度：`alt_vs8`、`alt_vs100`、`alt_fs40`。
  - 程序个数：`cycle25`。
  - 只切换不画：`alt_nodraw`。
  - 同一程序下切换混合或顶点格式：`same_blendtoggle`、`same_attrtoggle`。
  - 交替加混合：`alt_blend`。
- 桌面上能跑通，跑完正常进入标题画面。包 `$PHONE/full0457/OoT3D-0.4.57.sisx`（SHA-256 `edea2854…ddad`），连同 `config.ini` 和 README 放在 `~/Downloads/OoT3D-Switch-0.4.57/`。`pytest -q tests` 113 项通过。

### 0.4.57 真机结果（`$PHONE/full0457/phone.csv`）

每组 6 轮的中位数，单位是 µs/次绘制。总计 = 提交循环 + `glFinish`。

| 组 | 总计 | Uniform | Draw | `glFinish` | 本线程 CPU |
| --- | ---: | ---: | ---: | ---: | ---: |
| same | 142.5 | 10.0 | 7.5 | 123.1 | 12.6 |
| alt | 160.6 | 10.9 | 5.0 | 140.0 | 13.7 |
| alt_nouni | 148.1 | 0 | 10.0 | 138.1 | 10.6 |
| alt_rows96 / alt_rows16 | 152.5 / 155.0 | | | | ~13.5 |
| alt_vs8 / alt_vs100 | 105.0 / 250.9 | | | 85.6 / 229.7 | ~14 |
| alt_fs40 | 170.0 | | | 147.5 | 14.0 |
| cycle25 | 182.5 | | | 159.7 | 14.3 |
| alt_nodraw | 65.0 | | | 55.0 | 6.6 |
| same_blendtoggle / same_attrtoggle / alt_blend | 162.5 / 160.0 / 158.1 | | | | ~14 |

- **绘制本身才是大头：** 即使只画一个三角形，每次绘制也要约 140 µs，几乎全部在 `glFinish` 里等后端，本线程 CPU 只有约 14 µs。
- **程序切换只多约 18 µs：** 轮换 25 个程序多约 40 µs。
- **基本无关的因素：** 常量行数、混合、顶点格式。
- **顶点着色器长度影响最大：** 每条乘加每次绘制约 1.5 µs。片元着色器影响很小。
- **对 0.4.56 结论的修正：** 游戏里切换后首个 `glUniform` 多出的约 45 µs，更可能是后端积压后提交被阻塞，而不是切换本身贵。村内每帧 120 次绘制，按每次 140 µs 以上算，后端至少要 17 ms。

## 2026-12-15 0.4.58：单次绘制开销基准（待真机）

- `switch_bench=2` 新增 12 组测试，目标改为 512×256（8×4 个块），用来区分绘制开销按什么增长：
  - 顶点数：3 / 300 / 3000；
  - 顶点着色器：8 / 40 / 100 条乘加，另加 100 条放在永不执行的常量分支里；
  - 屏幕覆盖：单块小三角形和铺满整个目标；
  - 是否上传常量、是否切换程序。
- 另加一个 `EPriorityAbsoluteVeryLow` 的空转线程，开跑前先在空闲时标定每毫秒的进度。之后按 `spin / (spin_per_ms × 墙钟)` 估算等待期间 CPU 空闲的比例，用来区分 GPU 忙和驱动在别的线程里耗 CPU。
- 包 `$PHONE/full0458/OoT3D-0.4.58.sisx`（SHA-256 `25cfafa0…fe47`），连同 `config.ini` 和 README 放在 `~/Downloads/OoT3D-Draw-0.4.58/`。桌面上能跑通，`pytest -q tests` 113 项通过。

### 0.4.58 真机结果（`$PHONE/full0458/phone.csv`）

每组 6 轮的中位数，单位是 µs/次绘制。

| 组 | 顶点 | 总计 | `glFinish` | 本线程 CPU |
| --- | ---: | ---: | ---: | ---: |
| vs8_v3 / vs40_v3 / vs100_v3 | 3 | 95.0 / 140.0 / 230.9 | 85 / 130 / 220 | ~9.5 |
| dead100_v3 | 3 | 256.2 | 245.0 | 9.6 |
| vs40_v300 / vs40_v3000 | 300 / 3000 | 232.5 / 875.0 | | ~9.8 |
| vs8_v3000 / vs100_v3000 | 3000 | 660.0 / 1580.6 | | ~9.5 |
| vs40_full / vs100_full | 6（铺满 32 块） | 1150.9 / 1400.0 | | 9.5 |
| vs40_v3_nouni | 3 | 132.5 | 120.9 | 7.4 |
| alt40_v3 | 3 | 150.0 | 135.0 | 10.6 |

- **耗时在 GPU：** 空转线程在所有组里都接近满速，等待期间 CPU 是空闲的，时间花在 GPU 硬件上，不是驱动在别的线程里耗 CPU。
- **单次绘制的固定开销：** 3 个顶点、8 条乘加也要约 95 µs，推到零指令约 83 µs。
- **顶点着色器在每次绘制上有固定成本：** 只画 3 个顶点时，每条乘加每次绘制约多 1.5 µs。100 条放在永不执行的分支里反而更慢（256 µs），QPU 编译器很可能把分支展平成条件执行，所以代码长度就等于执行量。
- **每个顶点的成本也随着色器长度增长：** 8、40、100 条乘加分别约为 0.19、0.25、0.45 µs/顶点。
- **屏幕覆盖：** 铺满 32 块比单块多约 1 ms。顶点着色器从 40 条加到 100 条，铺满时多 249 µs，单块时只多 91 µs。说明渲染时按块重跑顶点着色器，覆盖的块越多，顶点着色器的成本越高。
- **结论：** 808 的 GPU 每次绘制约 85 µs 加上顶点着色器的开销，而顶点着色器的开销还要按覆盖的块数放大。村内每帧 120 次绘制，游戏的顶点着色器又长（导出的 58 个顶点着色器中位数 116 行），这就是瓶颈。
- **可压缩的方向：** 导出的着色器里，位置先经模型矩阵（3 个 dot4），再经视图矩阵（3 个 dot4），最后经投影矩阵（4 个 dot4）。法线也是两次 3×3 变换加一次归一化。如果在 CPU 上把相邻的常量矩阵预先相乘，并在翻译时折叠成一次变换，位置链能从 10 个 dot4 降到 7 个，只算裁剪坐标的分箱阶段更能降到 4 个。另外还有 `picaMul` 的逐分量零判断。

## 2026-12-15 0.4.59：延后 Swap（待真机）

- **起因：** 拆解村内一帧（0.4.56，每帧 50.1 ms）：
  - 呈现请求后，渲染线程卡在上一帧的 `eglSwapBuffers` 约 12.4 ms，而游戏在 0.4 ms 时就已经把列表 1 放进队列了。
  - 列表 1–5 共约 24 ms，第 5 列表在 37.3 ms 完成，错过 33.3 ms 的截止。
  - 之后空等 12.9 ms 到第三次刷新。
  - 0.4.53 试过在第 5 列表后提前 `glFlush`，Swap 阻塞没有变化，所以它更可能在等显示或合成器，而不是等 GPU 画完。
- **做法：** 新增 `defer_swap`。0 关；1 开；2 按 CSV 窗口轮换“关、开、开、关”。开启时，呈现请求到来就先合成画面并推进帧计数，`eglSwapBuffers` 推迟到命令队列空闲 2 ms 后再调。如果下一次呈现请求先到，就先补一次 Swap。合成命令按 GL 的提交顺序先于下一帧的绘制执行，所以不需要复制 FBO。画面会多约一帧延迟。
- **CSV 新增 4 列：**
  - `defer_swap`：窗口的开关状态。
  - `idle_swaps`：空闲时发出的 Swap 次数。
  - `forced_swaps`：因下一次呈现请求先到而补发的 Swap 次数。
  - `early_swaps`：空闲 Swap 落在第 5 列表之前的次数。
  
  延后模式下，空闲 Swap 的耗时从 `wait_us` 中扣除，单独计入 `swap_us`。
- **桌面验证：** 村内画面正常，每窗约 18 次空闲 Swap、0–1 次补发、0–3 次早发。桌面的帧率没有参考意义。
- **包：** `$PHONE/full0459/OoT3D-0.4.59.sisx`（SHA-256 `a7cf0693…88d7`），连同 `config.ini`（`perf_log=1`、`defer_swap=2`）和 README 放在 `~/Downloads/OoT3D-DeferSwap-0.4.59/`。`pytest -q tests` 113 项通过。

### 0.4.59 真机结果（`$PHONE/full0459/phone.csv`，`defer_swap=2` 按窗口轮换）

按场景分组，帧加权平均。各时间列都是每帧 ms。“首列表排队”指列表 1 入队后等了多久才开始处理。

| 场景（窗口） | 组 | FPS | Swap | 首列表排队 | 与 Swap 重叠 | 第 5 列表完成 | 渲染线程空等 | 总 CPU |
| --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| 村内（97–127） | 关 | 20.0 | 12.99 | 12.78 | 12.32 | 40.09 | 9.50 | 71.3% |
| 村内（97–127） | 开 | 20.7 | 1.44 | 11.39 | 1.01 | 38.66 | 17.56 | 72.9% |
| 平台（61–96） | 关 | 23.8 | 11.00 | 12.54 | 11.94 | 33.87 | 7.76 | 70.1% |
| 平台（61–96） | 开 | 26.6 | 5.91 | 11.72 | 4.60 | 32.28 | 8.22 | 76.8% |
| 平台（128–147） | 关 | 27.8 | 10.16 | 10.05 | 9.45 | 31.59 | 4.29 | 77.4% |
| 平台（128–147） | 开 | 28.1 | 6.72 | 11.43 | 10.12 | 31.08 | 6.50 | 77.2% |

- **Swap 阻塞基本消失：** 村内空闲时再调 Swap，每帧只阻塞约 1.4 ms，下一次呈现请求前已全部换完（每窗约 20 次空闲 Swap，0 次补发）。说明原来那 13 ms 不是在等 GPU，而是在等合成器释放缓冲。
- **但列表 1 仍要排队约 11.4 ms：** 渲染线程这时并不在 Swap 里，空等时间反而多了 8 ms。也就是说，列表 1 到了，渲染线程却抢不到 CPU。游戏线程在 VBlank 后约有 10 ms 的逻辑要跑；3DS 优先级低于 0x20 的线程映射为 `EPriorityMore`，比渲染线程的 `EPriorityNormal` 高。原来 Swap 阻塞恰好和这段游戏逻辑重叠，所以去掉它也省不出时间。
- **效果：** 村内 FPS 只从 20.0 到 20.7。平台从 23.8 到 26.6，第二段平台 27.8 到 28.1。
- **单核 CPU 账：** 村内每帧渲染线程约 18 ms、游戏线程约 10.3 ms，30 FPS 时音频约 5 ms，合计约 33.6 ms，超过 33.3 ms。即使调度完全理想，村内也到不了稳定 30 帧，必须先降渲染线程的 CPU。

## 2026-12-15 0.4.60：CPU 采样剖析（待真机）

- **目的：** 0.4.59 证明村内要先降渲染线程 CPU，盘点见 [cpu-optimization.md](cpu-optimization.md)。现有计时只能分到“驱动”和“其余准备”，需要按函数和 GL 调用点拆开。
- **新开关 `cpu_profile=N`：** 启动 N 秒后，`profile` 线程（`EPriorityRealTime`）每 1 ms 遍历本进程所有线程：
  - 用 `GetCpuTime` 取上一毫秒用掉的 CPU 作为权重。
  - 用 `RThread::Context` 取被打断时的 PC 和 LR。
  - PC 落在 EXE 外（GL 驱动、euser 内核调用）时，从该线程栈上向上扫 2 KB，找最近 3 个落在 EXE 内的返回地址。
  - 记录写到 `E:\oot3d\profile.bin`（16 字节一条），并写出 `gl_info.txt`（GL/EGL 厂商、版本、扩展）。
  - 正常退出时由 `PerfClose` 停止采样并刷盘。
- **分析工具 `tools/cpu_profile.py`：** 用 ELF 符号表解析 EXE 内的 PC；客体 PC 换回原始地址；DLL 内的 PC 按模块（GLESv2、EGL、euser、libc）命名，并记到栈上找到的 runtime 调用者名下。可以按 perf 的 uptime 截取时段。测试：`tests/test_cpu_profile.py`。
- **桌面验证：** EKA2L1 没有实现这个 SVC，于是新增诊断补丁 0006（`EKA2L1_THREAD_CONTEXT=1`）。重编时补回了 0004、0005，模拟器以前的构建就含这两个补丁，漏掉会在首绘报 GL 1280。打开 0006 后线程名、PC、模块、调用栈解析全部正确，画面正常，没有 FATAL、panic、access violation 或 `MISSED_`。桌面的时间分布没有参考意义。
- **包：** `$PHONE/full0460/OoT3D-0.4.60.sisx`（SHA-256 `f3a68500…1f544`），同目录保存了符号解析用的 `oot3d.elf`。`~/Downloads/OoT3D-Profile-0.4.60/` 里有包、`config.ini`（`cpu_profile=10`）和 README。`pytest -q tests` 115 项通过。存档已校验，桌面配置已恢复。
- **0.4.61：** 真机只能从任务管理器结束进程，`PerfClose` 不会执行。采样线程改为每秒（每次写 tick 记录后）刷盘，被杀时最多丢 1 秒。包 `$PHONE/full0461/OoT3D-0.4.61.sisx`（SHA-256 `80e37147…03c5a`，同目录有 `oot3d.elf`），`~/Downloads/OoT3D-Profile-0.4.61/` 替换了 0.4.60 的测试目录。

### 0.4.61 真机剖析结果（`$PHONE/full0461/`：`profile.bin`、`phone.csv`、`gl_info.txt`）

用户先去平台（uptime 56–103 s），再去村口（104–121 s、141–173 s 两段）。

- **驱动扩展（`gl_info.txt`）：** VideoCore IV HW，OpenGL ES 2.0。**没有** `GL_OES_vertex_array_object`、`GL_OES_mapbuffer`，有 `GL_OES_vertex_half_float`、`GL_OES_compressed_ETC1_RGB8_texture`、`GL_OES_EGL_image`。硬件加速方向里 VAO 和 mapbuffer 两项作废。
- **线程 CPU（村口 141–173 s，730 帧，每帧 ms）：** gpu 15.1、Main（客体主线程）7.1、dsp-frame 5.1、guest7 1.5、其余约 0.8。合计约 29.6 ms，整机 CPU 约 66%，**单核没有跑满**。平台：gpu 13.5、Main 6.6、dsp-frame 4.7。
- **采样偏差：** 采样器取的是“上一毫秒用掉的 CPU”配“此刻 PC”。线程若在这一毫秒里干完活已经阻塞，PC 落在 euser 的内核调用桩（808 上 `0x804bf000–0x804c0000`），CPU 被记到等待点上。dsp-frame 的 5.1 ms 里 4.4 ms 就这样记到了 `AfterHighRes`，实际是混音。下表只用 PC 不在桩上的样本，按比例放大到线程总量（gpu 有 25% 样本在桩上）。
- **渲染线程热点（村口，每帧 ms，放大后）：**

  | 位置 | ms | 说明 |
  | --- | ---: | --- |
  | `RunCommandList` | 2.46 | 约一半样本停在读命令字的下一条指令：命令表读缓存未命中 |
  | `Write` | 1.81 | 样本散在一长串寄存器区间比较上 |
  | 驱动 ← `Draw` | 1.74 | GL 驱动内部 |
  | `VertexSnapshot::EqualRange` | 1.66 | 已有 128 字节预取，仍主要停在载入上 |
  | 驱动 ← `GlStateCache::BindTexture` | 1.65 | 栈扫描归属，可能混入其他 GL 调用 |
  | `Draw`（自身） | 1.42 | |
  | `HashBytes` | 0.48 | |
  | `SetAttributes` + 驱动 | 0.80 | |
  | `FastUniformBurst` | 0.42 | |

  另有内核调用桩上的原始权重：`Draw` 1.54、`GpuThread` 1.04、Swap 0.70、`PerfNowUs`/`PerfGpuCpuUs` 0.32（计时本身的开销）。
- **计时开销：** 同一次运行里，`draw_timing=0` 的窗口比 `=1` 的快不少：村口第二段 24.4 对 20.3 FPS，平台 27.2 对 24.7。以前报的“村内 20 FPS”含这部分开销；不开细分计时时村口约 24–25 FPS（这次还开着剖析）。0.4.59 的 defer_swap 两组都是 `draw_timing=1`，对照不受影响。

## 2026-12-15 0.4.62：第一批渲染线程 CPU 优化（待真机）

`cpu_opt` 开关（0 关，1 开，2 按 `00110011` 轮换 CSV 窗口，与 `draw_timing` 的 `10011001` 交叉均衡），CSV 新增末列 `cpu_opt`（200 个逗号）。开启时：

1. **命令表预取：** `RunCommandList` 每条命令前 `PLD` 256 字节之后的位置；跳进子缓冲时先预取开头 256 字节。
2. **寄存器写入查表：** `WriteFast` 用编译期生成的 768 项分类表代替 `Write` 里一长串区间比较，镜像和光照代数也编进表里。`tests/pica_test.cpp` 新增随机命令表差分测试（200 轮，每轮约 1900 字），两条路径的 `PicaState` 与各代数增量必须一致；人为改坏 `WriteFast` 的 gas 索引能被抓到。
3. **顶点比对深预取：** `EqualRange` 预取距离 128 → 320 字节，入口先预取前 160 字节。

桌面（EKA2L1，`cpu_opt=1`）：画面正常，没有 FATAL、panic、access violation 或 `MISSED_`，CSV `cpu_opt` 列全为 1。存档与 `save-backup-1214` 一致，桌面配置已恢复。`pytest -q tests` 115 项通过。

- **包：** `$PHONE/full0462/OoT3D-0.4.62.sisx`（SHA-256 `c4cf93cf…7c6680`，同目录有 `oot3d.elf`）。`~/Downloads/OoT3D-CpuOpt-0.4.62/` 里有包、`config.ini`（`perf_log=1`、`show_fps=2`、`cpu_opt=2`）和 README。
- **判读：** 只比 `draw_timing=0` 的窗口里 `cpu_opt` 开和关的 FPS、`gpu_cpu`、`wait`；`draw_timing=1` 的窗口看 `cmd_us` 等分项。

### 0.4.62 真机结果（`$PHONE/full0462/phone.csv`，172 窗）

用户先平台（53–112 s）后村口（113–188 s）。按 4 窗一组配对：`draw_timing=0` 时比相邻的第 1、2 窗，`=1` 时比第 0、3 窗；去掉 FPS < 15 和加载窗。差值为开减关，± 为标准误。

| 场景 | 计时 | 对数 | FPS | 渲染线程 CPU（ms/帧） | 命令执行墙钟（ms/帧） |
| --- | --- | ---: | --- | --- | --- |
| 平台 | 关 | 14 | 29.55 对 29.38（+0.17±0.20） | 12.62 对 12.94（−0.32±0.08） | −0.54±0.17 |
| 平台 | 开 | 15 | +0.79±0.69 | −0.36±0.23 | −0.57±0.39 |
| 村口 | 关 | 19 | 24.30 对 24.06（+0.24±0.38） | 14.24 对 14.73（−0.50±0.10） | −0.22±0.58 |
| 村口 | 开 | 17 | +0.55±0.80 | −0.42±0.35 | −0.47±0.66 |

- 渲染线程 CPU 稳定少 0.3–0.5 ms/帧（约 3%），FPS 变化在误差内。用户没有报告画面异常。
- 村口在 20 和 25–30 FPS 之间随视角跳动。不开计时的窗口里，每帧渲染线程 CPU 14.2 + Swap 阻塞 11.1 + 等列表 8.4 ≈ 33.7 ms，刚好卡在 30 FPS 的 33.3 ms 线上。
- 处理：`cpu_opt` 默认改为 1，保留 0 作回退（D106）。

### 0.4.62 + `defer_swap=2` 真机结果（`$PHONE/full0462/phone_defer.csv`，157 窗）

配置 `perf_log=2`（全程计时）、`cpu_opt=1`、`defer_swap=2`。按 4 窗一组配对（第 1 对第 0 窗、第 2 对第 3 窗），去掉 FPS < 12 的窗口。差值为开减关。

| 场景 | 对数 | FPS | Swap 阻塞 | 渲染线程空等 | 第一张表排队 | 第五张表完成 |
| --- | ---: | --- | --- | --- | --- | --- |
| 平台 | 23 | 26.20 → 27.46（+1.26±0.46） | 9.80 → 4.28 | 5.65 → 8.76 | 11.63 → 9.54 | 32.5 → 31.5 |
| 村口 | 37 | 21.41 → 22.18（+0.78±0.45） | 11.23 → 3.88 | 9.57 → 14.00 | 12.76 → 11.84 | 37.6 → 37.0 |

- 平台收益显著，村口偏正。Swap 省下的时间大半变成空等，说明之后卡的是命令表来得晚。`defer_swap` 默认改为 1（D107）。
- **30 FPS 的 CPU 预算（按 0.4.61 剖析的各线程每帧耗时换算到 30 帧/秒，系统其他进程按用户 perfmon 观察约 +10%）：** 村口约 950 ms/s，几乎占满单核；平台约 850–880 ms/s。所以村口先是总 CPU 不够，平台则主要是线程之间互相等出来的空档。

## 2026-12-15 0.4.63：清理开关、渲染线程优先级对照、GL 驱动函数解析（待真机）

- **清理（D108）：** `cpu_opt` 和 `defer_swap` 两个开关连同旧路径一起删除。`Write` 只保留查表分派，命令表和顶点比对的预取固定开启（`kComparePrefetch=320`、`kCompareWarm=160`），交换缓冲区固定延后到空闲时。CSV 删去 `defer_swap`、`cpu_opt` 两列，末尾换成 `gpu_priority`（199 个逗号）。旧 `config.ini` 里的这两行会被忽略。`pica_test` 里新旧路径的差分测试随旧路径一起删除。
- **`gpu_priority`：** 0 为 `EPriorityNormal`（与游戏主线程相同），1 为 `EPriorityMore`（高于游戏主线程，与优先级 < 0x20 的客体线程和音频输出线程相同，低于 dsp-frame），2 按 `AbForWindow`（`00110011`）轮换。渲染线程在每轮等待前比较并调用 `RThread().SetPriority`。
- **剖析器记录函数地址：**
  - 新增 `kExport`（GLESv2、EGL、euser、libc 的全部导出序号与地址，连续 256 个空位停止）。
  - 新增 `kImport`（`_GLOBAL_OFFSET_TABLE_` 之前 4 KB 内落在 EXE 代码段里的每个字，即 `.got.plt` 的运行时值）。
  - `tools/cpu_profile.py` 用 ELF 的 `R_ARM_JUMP_SLOT` 重定位给导入槽命名，这部分是精确的。导出序号用 SDK `proxies/*.dso` 命名，但 SDK 与固件的序号会错位：桌面上 GLESv2、EGL 整体差 1，euser 分段错位。所以用导入地址校准，校准出的名字前面带 `~`。留一法核对 290 个导入，265 个命名正确。驱动内部的 PC 按最近的导出入口记为“名字+偏移”，偏移上限 64 KB。
- **桌面：** 剖析记录齐全，407 个导入槽全部命名，`gpu_priority` 列按 `1100` 轮换。从存档选择进入树屋，画面正常，没有 FATAL、panic、access violation 或 `MISSED_`。存档一致，配置已恢复。`pytest -q tests` 118 项通过。
- **包：** `$PHONE/full0463/OoT3D-0.4.63.sisx`（SHA-256 `1c276ce0…747726`，同目录有 `oot3d.elf`）。`~/Downloads/OoT3D-Priority-0.4.63/` 里有包、`config.ini`（`perf_log=1`、`show_fps=2`、`gpu_priority=2`、`cpu_profile=10`）和 README。
- **判读：** 优先级比 `draw_timing=0` 窗口里 `gpu_priority` 开关的 FPS、第一张表排队、第五张表完成时刻，同时留意 `dsp` 跳帧和音频补齐计数。驱动部分用 `tools/cpu_profile.py --elf $PHONE/full0463/oot3d.elf` 看 `[gl…]` 和 `[~…]` 条目。

### 0.4.63 真机结果（`$PHONE/full0463/`：`phone.csv` 175 窗，`profile.bin`）

`gpu_priority=2`（第 0、1 窗提到 `EPriorityMore`），配对比较第 1 对第 2 窗（不计时）和第 0 对第 3 窗（计时）。

| 场景 | 计时 | 对数 | FPS（提高/普通） | 整进程 CPU% | 渲染线程空等 ms/帧 | 第五张表完成 ms |
| --- | --- | ---: | --- | --- | --- | --- |
| 平台 | 关 | 12 | 20.8 / 27.1 | 58.7 / 70.8 | 27.8 / 11.5 | 29.1 / 30.6 |
| 平台 | 开 | 12 | 20.9 / 25.6 | 59.7 / 70.5 | 26.7 / 10.5 | 30.5 / 33.4 |
| 村口 | 关 | 17 | 20.1 / 22.1 | 61.4 / 64.8 | 28.3 / 15.2 | 30.5 / 36.6 |
| 村口 | 开 | 17 | 20.3 / 20.8 | 62.6 / 65.9 | 25.8 / 16.7 | 28.6 / 37.8 |

- 提高渲染线程优先级后，渲染确实做完得更早（第五张表早 1.5–7 ms），但帧率掉到 20 左右，CPU 反而更闲、渲染线程空等翻倍。游戏逻辑被渲染线程抢占后赶不上 VBlank 节拍，整帧落到 3 个周期，也就是说**关键路径在游戏逻辑交出命令表这一侧**（D109）。
- **剖析：** `libGLESv2.dll` 的导出都是相隔 8 字节的转发跳板（`0x7e968268` 起），`gl*` 入口本身几乎不占时间。驱动的真正代码在另一个没有导出的模块里（`0x7eec0000–0x7eee0000`），所以这一版还叫不出驱动内部的名字。euser 内核调用桩附近的样本被就近命名成 `~E32Loader…`、`~UserSvr::ExecuteInSupervisorMode` 一类，实际是线程阻塞或进内核。

## 2026-12-15 0.4.64：渲染线程降优先级对照、跟随 GL 转发跳板（待真机）

- **`gpu_priority`：** 改为 1 = `EPriorityLess`（低于游戏主线程），2 = 在普通和降低之间轮换。提高一档的选项已删除。
- **剖析器：** 对属于 GLESv2/EGL 导出的导入地址，记下跳板前 4 个字（`kStub` 0、1），并解引用其中 ARM `ldr rX, [pc, #imm]` 的字面量（`kStub` 2）。只读已知导出，避免把 `.got.plt` 附近的非地址字当指针读。`tools/cpu_profile.py` 的 `stub_targets` 跟随 ARM `b` 和字面量，把真正的实现入口记为 `名字@impl`。桌面模拟器的 GL 是 HLE（跳板为 `svc`），只能验证不崩。
- **桌面：** 进入树屋正常，零报错，`gpu_priority` 列 `1100` 轮换，存档一致，配置已恢复。`pytest -q tests` 119 项通过。
- **包：** `$PHONE/full0464/OoT3D-0.4.64.sisx`（SHA-256 `83599ad6…d4076a`，同目录 `oot3d.elf`），`~/Downloads/OoT3D-Priority-0.4.64/`（`perf_log=1`、`show_fps=2`、`gpu_priority=2`、`cpu_profile=10`）。

### 0.4.64 真机结果（`$PHONE/full0464/`：`phone.csv` 187 窗，`profile.bin`，`gl_info.txt` 与 0.4.61 相同）

`gpu_priority=2`（第 0、1 窗降到 `EPriorityLess`），配对比较。

| 场景 | 计时 | 对数 | FPS 差（降低 − 普通） | 渲染线程空等 ms/帧（降低/普通） |
| --- | --- | ---: | --- | --- |
| 平台 | 关 | 13 | −1.34±0.82（26.5 / 27.8） | 14.7 / 11.3 |
| 平台 | 开 | 12 | +0.50±1.02 | 13.0 / 9.8 |
| 村口 | 关 | 19 | −1.08±0.46（24.3 / 25.3） | 17.1 / 10.6 |
| 村口 | 开 | 19 | −0.53±0.78 | 19.3 / 14.7 |

- 降低也略差：渲染线程和游戏主线程同为 `EPriorityNormal`、轮流用核最好（D110）。
- **GL 跳板：** 808 的 `libGLESv2.dll` 每个入口是 `ldr ip, [pc, #a]; ldr pc, [ip, #b]`，`ip` 指向 `0x7e96c004` 的函数表，真正入口要再读一次表。
- **DSP 线程：** 村口每秒约 130 ms CPU。其中 83% 的样本停在 `AfterHighRes` 的内核桩上，有阻塞偏差。CSV 里 `dsp_mix_us` 约 50 ms/秒，所以混音本身约占 5%，其余是每秒约 200 次唤醒的开销或采样偏差，有待确认。

## 2026-12-15 0.4.65：删除 gpu_priority，剖析器跟随 GL 函数表（未上真机，被 0.4.66 取代）

- 删除 `gpu_priority` 开关和 CSV 列（198 个逗号）。`AbForWindow` 保留给以后的同包对照。
- 剖析器在 `ldr rX, [pc, #a]` 后紧跟 `ldr pc, [rX, #b]` 时，再读一次表项，记为 `kStub` 第 3 部分。`stub_targets` 优先用表项，真正的驱动入口记为 `名字@impl`。
- 桌面：进树屋正常，零报错，存档一致，配置已恢复。`pytest -q tests` 119 项通过。
- 包：`$PHONE/full0465/OoT3D-0.4.65.sisx`（同目录 `oot3d.elf`），`~/Downloads/OoT3D-Profile-0.4.65/`（`perf_log=1`、`show_fps=2`、`cpu_profile=10`）。

## 2026-12-15 0.4.66：音频混音核心重写与半速混音对照

用户决定不再追 GL 驱动，转向音频。0.4.65 没有上真机；0.4.64/0.4.65 为追踪 GL 跳板加的 `kStub` 记录和 `stub_targets` 已删除，DLL 导出、导入命名保留。

**OoT3D 的实际音频负载**（桌面临时统计，2000 帧一组，统计代码已删）：

- 每帧约 11–14 个活跃声部，全部是单声道 ADPCM，全部用四抽头多相插值，三组系数表都用到。
- 速率约一半低于 1，约 45% 在 1–2，5–8% 高于 2，没有正好等于 1 的。
- 没有滤波器，没有环绕。
- 增益只在主总线和第一条辅助总线的前置左右声道；第二条辅助总线交给游戏自己处理（`aux_bus_enable`）。
- 第一条辅助总线开着效果；`rear_ratio` 为 0x8000，立体声输出，软削波。
- 旧实现约 12% 的声部帧走逐样本慢路径，原因是跨缓冲区或速率高于 2。

**改动**（`runtime/src/audio/dsp_core.cpp`）：

- 混音缓冲改成按声道分平面，和共享内存里中间混音的布局一致，存取直接 `memcpy`，不再转置。
- 声部的帧缓冲和解码窗口挪到所有声部共用的暂存区：原来 24 个声部各带约 1.3 KB，现在只有一份约 2 KB，减少每 4.9 ms 一次的缓存污染。
- 块解码覆盖所有情况：立体声、跨缓冲区（按 `Next()` 的语义逐段衔接）和速率 4 以内，只有速率高于 4 才走逐样本路径。
- ARMv6 DSP 指令：
  - ADPCM 预测用 `smlad` 加 `ssat`，按字节一次解两个样本。
  - 多相插值用打包成 16 位的系数表做两次 `smlad`。
  - 混音用 `smlawb`/`smlawt`，按字对齐读取，4 路展开。
  - 主机测试用的是等价的 C 实现。
- 只清零上一帧写过的混音平面；后置声道没有被写过时跳过；所有增益为零的声部只推进窗口和相位，不做插值。
- **半速混音**（`audio_lite`，0 关、1 开、2 按 CSV 窗口交替，模式 `00110011`）：
  - 声部以两倍步长产生 80 个输出，固定用最柔和的第 0 组系数。效果和总混音也只处理 80 个样本。
  - 给游戏的中间混音每个样本写两遍，游戏送回的取偶数位。
  - 最后用四抽头半带插值 `(-a + 9b + 9c - d) / 16` 还原到 32728 Hz。
  - 缓冲位置和声部状态与原速率逐位一致。
- 混音计时改用 `User::FastCounter`（按 HAL 频率累计换算，桌面是 32768 Hz），DSP 线程 CPU 时间改为每 20 帧读一次。CSV 末尾加 `audio_lite` 列（200 列）。

**验证：**

- **黄金哈希：** `tests/dsp_fuzz.h` 是随机应用流量生成器，覆盖率 98%，6 个种子各 700 帧。生成器只用整数构造浮点数，因为主机 clang 会把 `a + b * c` 融合成 FMA，而 VFPv2 不会。
  - 旧实现（只把 ADPCM 预测的 32 位回绕写成显式，ARM 上行为不变）的哈希写进 `dsp_core_test.cpp`，新实现在主机上逐位一致。
  - UBSan/ASan 无报告。
- **ARMv6：** `tests/dsp_arm_run.py` 用 runtime 自己的编译参数把混音核心编成 ARMv6，在 Unicorn 的 ARM1176 上跑同样的随机流量。
  - 结果和主机的黄金哈希一致。
  - 半速模式的声部状态哈希与原速率一致。
  - 已接入 `tests/test_dsp_core.py`；需要 Unicorn 和 pyelftools，缺了就跳过。
- **指令数**（Unicorn 计数，按 OoT3D 配置每帧 12 个声部，`memcpy` 用按字实现）：

  | 版本 | 每帧指令数 | 相对旧版 |
  | --- | ---: | ---: |
  | 旧版 | 220,503 | — |
  | 新版 | 138,216 | −37% |
  | 半速 | 102,320 | −54% |

  - -O3 让旧版少 8%，对新版没有变化。
  - 808 上全部 runtime CPU 中 Thumb 代码只占 1.4%，而且都是 SDK 库函数（`memcmp`、`__muldi3`），全 ARM 没有收益。
- **桌面：**
  - 两种模式各录 145 秒最终混音（`dump_audio`，存在 `~/Developer/oot3d-local/audio-lite-test/`）。2 kHz 以下各频段电平差在 0.3 dB 以内。
  - 线性上采样会让 12–16 kHz 多出约 15 dB 镜像。用完整速率数据模拟，四抽头半带插值后这个频段比原速率还低 3 dB。
  - `audio_lite=2` 时列按 `1100` 交替，半速窗口每次混音时间少 29%（桌面是 JIT，只看方向）。
  - 进树屋画面正常，零报错，存档一致，配置已恢复。
  - `pytest -q tests` 119 项通过。
- **包：** `$PHONE/full0466/OoT3D-0.4.66.sisx`（同目录 `oot3d.elf`，SHA-256 `6c18d96e…7fd603`），`~/Downloads/OoT3D-Audio-0.4.66/`（`perf_log=1`、`show_fps=2`、`audio_lite=2`）。

0.4.64 村口的基线：dsp-frame 每秒约 130 ms CPU。真机要看的：

- 原速率窗口的 `dsp_cpu_pct`、`dsp_mix_us`，与 0.4.64 比。
- 半速和原速率的配对 FPS。
- 用户对半速音质的听感。

### 0.4.66 真机结果（`$PHONE/full0466/phone.csv`，163 窗）

- **听感：** 用户听不出半速和原速率的差别。
- **半速对照**（配对，FPS 都在 20 以上的窗口）：

  | 计时 | 对数 | FPS（半速 / 原速） | 每次混音（µs） | DSP 线程 CPU |
  | --- | ---: | --- | --- | --- |
  | 关 | 36 | 28.8 / 28.6（+0.25±0.23） | 315 / 387 | 7.1% / 8.4% |
  | 开 | 31 | 28.3 / 27.8（+0.41±0.38） | 319 / 394 | 7.3% / 8.6% |

  混音时间只少 19%，而指令数少 26%。每帧约 10 万条指令要 315 µs，相当于每条指令约 4 个周期，说明访存是主要开销。
- **与 0.4.64 按场景比**（按每帧绘制数分场景：平台约 78，村口约 102）：

  | 场景 | 版本 | FPS | DSP 线程 CPU |
  | --- | --- | --- | --- |
  | 平台 | 0.4.64 | 25–28 | 11–13% |
  | 平台 | 0.4.66 | 约 28.7 | 7.4–8.1% |
  | 村口 | 0.4.64 | 20–25 | 11–15% |
  | 村口 | 0.4.66 | 26.8–29.0 | 7.4–9% |

  - DSP 线程每秒省下约 40–50 ms CPU。
  - FPS 的对比有混杂因素：0.4.64 开着 `cpu_profile=10`，而且一半窗口降了渲染线程优先级；只看同级窗口，0.4.64 平台 27.8、村口 25.3。
  - 0.4.64 的 `dsp_mix_us` 用的是 `UniversalTime`，偏低，不能和 FastCounter 的值比。

## 2026-12-15 0.4.67：半速混音设为默认，删除 audio_lite 开关

- 按 D112，DSP 服务构造时固定 `SetLite(true)`。`audio_lite` 配置键、对照逻辑和 CSV 列都删了（CSV 回到 199 列）。
- `Core::SetLite` 保留：原速率路径和半速共用同一份代码，黄金哈希测试靠原速率逐位锁定这份代码。
- 桌面：进树屋正常，零报错，存档一致。
  - 这次 FPS 只有约 20。同时段 0.4.66 的半速和原速率也都在 20 左右，Mac 负载 2–3.6，属于环境因素。
  - `pytest -q tests` 119 项通过。
- 包：`$PHONE/full0467/OoT3D-0.4.67.sisx`（SHA-256 `b32da975…f008bd`），`~/Downloads/OoT3D-0.4.67/`（不带 config）。
