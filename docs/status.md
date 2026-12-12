# 进度

## 里程碑

| 阶段 | 状态 | 门禁证据 |
| --- | --- | --- |
| 环境搭建 | 完成 | 见下方日志 2026-12-11 |
| M0 工具链与 EKA2L1 陷阱基座 | 完成 | 见下方日志 2026-12-11 M0、M0 GDB |
| M1 离线分析器 | 完成 | 见下方日志 2026-12-11 M1 |
| M2 加载器 + 最小 HLE，跑到首帧提交 | 完成 | 见下方日志 2026-12-11 M2 门禁 |
| M3 PICA200 → GLES2 与输入 | 进行中 | 见下方日志 2026-12-12 M3 |
| M4 音频、存档、全流程回归 | 进行中 | 见下方日志 2026-12-12 M4、`docs/handoff-mac.md` |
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
8. [ ] 门禁：运行中收集到的全部 GLSL 通过 `validate_shaders.py`（目前收集的 264 个全部通过，含 21 个带雾的；随场景增加继续收集）。
9. [ ] 片元光照（LUT）、气体雾（mode 7）、几何着色器、立方体贴图；遇到的场景缺什么补什么。雾（mode 5）已完成。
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
