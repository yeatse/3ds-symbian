# 决策记录

对 `SPEC.md` 的修订和已定决策。与 SPEC 冲突时以本文件为准。新决策追加在末尾，
写明日期、谁拍板、理由和对 SPEC 的影响。

## D1 目标版本：CTR-P-AQEW（2026-12-11，用户确认）

- 用户手里的资源是中文版 `CTR-P-AQEW`，程序 ID `000400000008F900`，NCCH 版本 2。
  SPEC §0 原本建议用美版 v1.0。
- 固定以这一份为唯一目标。哈希和布局见 `docs/title-aqew.md`。
- 影响：zeldaret、Randomizer 等社区符号和偏移都基于美版或欧版，只能用来对照理解，
  分析结果必须来自本版本的 code.bin。

## D2 工具链：symbian-platform SDK（2026-12-11，用户确认）

- runtime 用 `/root/symbian-sdk`（symbian-platform 0.3.3）构建：clang/lld，ARMv6 目标，
  原生完成 ELF→E32 转换，按 `symbian.toml` 的 `[package]` 表打 SIS。
- 替代 SPEC 里的 `arm-none-eabi-gcc + elf2e32 + makesis`：
  - SPEC M0 第 1 项改为"`symbian app build` 能构建 runtime"，已经满足。
  - `runtime/CMakeLists.txt` 使用 SDK 的 `symbian_add_executable`，不手写工具链。
  - `runtime/pkg/oot3d_symbian.pkg` 取消，打包信息放在 `runtime/symbian.toml`。
- 浮点：SDK 默认 soft-float。需要硬件浮点时设 `SYMBIAN_TARGET_FPU=vfpv2`，生成 VFPv2
  指令，但调用约定仍是 soft-float，等价于 SPEC 要求的 `-mfpu=vfp -mfloat-abi=softfp`。
  游戏代码本身的 VFP 指令照原样执行，不受这个选项影响。
- 待定（M0 内决定，不需要问用户）：是否默认打开 vfpv2，以实测结果为准。

## D3 EKA2L1 陷阱补丁：环境变量开关，直接改 /root/EKA2L1（2026-12-11，用户确认）

- 补丁文件存放在 `eka2l1-patch/`，应用到服务器上的 `/root/EKA2L1` 工作树，重新构建后使用。
- 由环境变量 `OOT3D_TRAP_ENABLE=1` 开启，默认关闭，平时使用不受影响。
- 这是诊断工具，不往 EKA2L1 上游提交。

## D4 仓库只放服务器本地（2026-12-11，用户确认；已被 D7 取代）

- `/root/oot3d-symbian`，只有本地 git，没有远端。以后需要远端再定。

## D5 游戏资源放在仓库外（2026-12-11）

- 原始 CIA 和解包结果放在 `/root/oot3d-local/`（权限 700）。仓库里的 `local_assets` 是指向它的
  软链接，并被 gitignore，以满足 SPEC §0 第 5 条。
- 解包用 `tools/extract_cia.py`，只接受已解密（NoCrypto）的 NCCH，不含也不需要任何主机密钥。

## D6 模拟器运行方式：连接常驻的 EKA2L1（2026-12-11）

- `symbian app run` 已配置为连接常驻的 EKA2L1（全局设置 `control = http://127.0.0.1:8767`，
  实现在 symbian-platform 的 `eka2l1-attached` 分支）。它的流程是构建、打 SIS、通过模拟器
  自己的安装器安装、按 UID 启动、截图，再等应用退出或超时。
- 这种方式不能用 `sdk-debug` 起带 GDB 的独占实例。需要 GDB 时，在 EKA2L1 的 `config.yml`
  里打开 `enable-gdb-stub`，用 `scripts/eka2l1_restart.sh` 重启，再用
  `gdb-multiarch` 连接 `localhost:24689`（M0 时验证这条路能不能走通）。

## D7 GitHub 私有仓库，开发留在服务器，可一键迁移（2026-12-11，用户确认）

- 远端：`yeatse/oot3d-symbian`（private）。每台开发服务器有自己的 deploy key（只对本仓库可写，
  私钥在 `/root/.ssh/oot3d_deploy`），通过 `~/.ssh/config` 里的 `github-oot3d` 别名推送。
  服务器上不存放用户账号的通用 GitHub 凭据。
- 开发尽量都在服务器上进行。换服务器用 `scripts/migrate.sh`，见 `docs/migration.md`。
- 游戏数据和 EKA2L1 数据只在服务器之间直接复制，不经过 GitHub。

## D8 M1 分析器的判定规则（2026-12-11）

- `svc #N; bx lr` 不在函数入口时（比如函数尾声恢复 LR 之后），把 SVC 本身当包装函数入口，
  打 `SVC_WRAPPER_B`。它和入口处的同编号包装函数行为相同；同一编号如果有两种函数体，
  分析器报错，不打补丁。
- 重定位只做高置信度的值，规则见 `risks.md` R10。
- `APP_HEAP_BASE` 只认 ControlMemory 调用前 0x100 字节内用到的 `0x08000000` 字面量。本版本
  没有这样的字面量，堆基址由 runtime 在 ControlMemory 的 HLE 里通过出参返回。
  （M2 补记：游戏不用这个出参，堆基址来自一条 `mov` 立即数，见 D10。）
- capstone 5.0.7 的寄存器访问信息有两处不对：`bx lr` 不算读 LR，`svc` 算写 LR。解码器按指令
  编码自己修正，否则 LR 活跃度会整体出错。

## D9 补丁格式 v2：新增 `PATCH_TLS_SITE_B`（2026-12-11，用户确认）

- 4 处内联 MRC 之后 LR 仍活跃（见 `status.md` M1 日志），`TLS_INLINE_BL` 会破坏 LR。
- 新增 `PATCH_TLS_SITE_B = 5`：在站点放 `B(cond)`，跳到 runtime 为该站点生成的桩
  `bic Rd, sp, #0x3FC00; bic Rd, Rd, #0x3FC; b site+4`，完全不碰 LR，条件不成立时直接执行下一条。
  `arg0` 是 Rd（0–12）。
- 只用于 LR 活跃的 MRC；其余站点仍用 SPEC 原来的类型。`FORMAT_VERSION` 升到 2，
  `tools/patch_format.py` 和 `runtime/src/patch_format.h` 同步修改。
- 桩的编码参考 `tools/codebin/patching.py` 的 `tls_site_stub`，门禁测试会检查它。跳板区内桩的位置
  由 runtime 决定。

## D10 补丁格式 v3：新增 `PATCH_HEAP_BASE_SITE`（2026-12-11，用户确认）

> v4 起改名为 `PATCH_REGION_BASE_SITE`，见 D11；`REL_APP_HEAP_BASE` 在 v5 并入 `REL_REGION_BASE`，见 D12。

- M2 实测：启动代码 `0x00100250` 用 `mov r0, #0x8000000` 把应用堆基址交给分配器初始化，
  不读 ControlMemory 的出参；堆增长时按 `0x08000000 + 偏移` 算 ControlMemory 的地址参数。
  runtime 的 ControlMemory 按偏移处理地址参数，所以只剩这一条立即数要改。不改的话分配器
  会把 `0x0800xxxx` 当成堆，读写落到别的 chunk 上，最后访问违例。
- 新增 `PATCH_HEAP_BASE_SITE = 6`：站点放 `B(cond)` 到 runtime 生成的桩
  `ldr Rd, [pc]; b site+4; .word 堆基址`，`arg0` 是 Rd（0–12）。和 `TLS_SITE_B` 共用逐点桩区。
  `FORMAT_VERSION` 升到 3。runtime 在加载镜像之前先建好堆 chunk，桩里直接写宿主地址。
  顺带实现了 `REL_APP_HEAP_BASE`。
- 分析器规则：ARM 的 `mov Rd, #0x08000000`，前后 0x40 字节内、同一函数里有对"堆相关函数"的调用
  （ControlMemory 包装函数，以及直接调用它们的函数）。本版本 4 处这样的立即数里只有这一处命中，
  另外 3 处是条件执行的位标志。报告列出命中的站点，合成测试同时覆盖命中和不命中两种情况。

## D11 补丁格式 v4：`PATCH_REGION_BASE_SITE`（2026-12-11，用户确认）

- 除了应用堆，启动代码还用立即数指定另外两段固定地址的内存：`0x10000000`（64MB，下称 MAP）和
  `0x0E000000`（32MB，下称 AUX），用 ControlMemory 在里面按需提交。
- `PATCH_HEAP_BASE_SITE = 6` 改名为 `PATCH_REGION_BASE_SITE`，编号和桩不变，`arg1` 是区域：
  0 APP_HEAP、1 MAP、2 AUX。`FORMAT_VERSION` 升到 4。
- runtime 给 MAP、AUX 各建一个 disconnected chunk 当窗口，ControlMemory 落在窗口里的地址按
  页提交。区域原地址和大小在 `patch_format.h` / `tools/patch_format.py` 里各有一份，门禁测试比对。

## D12 补丁格式 v5：`REL_REGION_BASE`，新增 VRAM 区域（2026-12-11，用户确认）

- 游戏的 CPU 代码直接读写 VRAM（`0x1F000000`，6MB），比如读帧缓冲。原样保留这些地址会在宿主上
  访问违例。
- RelocType 4 `REL_APP_HEAP_BASE` 改为 `REL_REGION_BASE`：`RelocEntry` 多一个 `region` 字节
  （偏移 9），结果是 `RegionBase(region) + addend`。区域新增 3 VRAM。`FORMAT_VERSION` 升到 5。
- runtime 在 InitMemory 时把 VRAM 窗口整段提交。
- 分析器规则：字面量池里落在 `[0x1F000000, 0x1F600000)` 且低 16 位为 0 或 0xFFFF 的字算 VRAM
  bank 地址，生成 `REL_REGION_BASE` VRAM（本版本 5 个）；`mov Rd, #0x1F000000`（任意条件）生成
  `REGION_BASE_SITE` VRAM（1 处，`0x00276F18`）。

## D13 补丁格式 v6：`PATCH_REGION_IMM_SITE`，新增 LINEAR 区域（2026-12-11，用户确认）

- M2 帧循环在第 84 帧左右停住。原因是 GX RequestDma 用 `add ip, r0, #0xE1000000;
  cmp ip, #0x600000` 判断目标是否在 VRAM，VRAM 重定位之后目标是宿主地址，DMA 被跳过，
  完成中断永远不来。线性内存（`0x14000000`，128MB）的区间判断也是同样的写法。
- 新增 `PATCH_REGION_IMM_SITE = 7`，只用于 ADD/SUB/CMP/CMN 的立即数等于 ±(区域原基址 + k)、
  0 ≤ k ≤ 区域大小的指令。站点放 `B(cond)` 到 32 字节的桩：
  `push {rS}; ldr rS, [pc, #8]; <原指令的寄存器形式，条件 AL>; pop {rS}; b site+4; .word C'`。
  正向立即数 `C' = C + delta`，负向 `C' = C - delta`，`delta = 宿主基址 - 原基址`。
  `arg0` 是临时寄存器 rS（r0–r12 里不等于 Rd、Rn 的最小编号），`arg1` 是区域。
- 区域新增 4 LINEAR，宿主基址是线性内存 arena 的起点，arena 上限从 64MB 提到 128MB。
  `FORMAT_VERSION` 升到 6。
- 分析器只对 LINEAR 和 VRAM 生成这种补丁，规则两条：
  - 偏移形式：`add/sub Rd, Rn, #-base` 之后 1–2 条内跟 `cmp Rd, #size`。
  - 上下界成对：`cmp x, #base` 之后 4 条内跟 `cmp y, #base+size`。
  本版本 11 处：VRAM `0x00179DE8`、`0x002D49B0`；LINEAR `0x0015FF10`、`0x0015FF1C`、`0x001A1C98`、
  `0x001A1D40`、`0x001A1D48`、`0x001A1EA4`、`0x001A1F30`、`0x001A1F38`、`0x002D499C`。
- 不处理的：`0x002C3B70`、`0x002C3B7C`（`#0xE5000000`）、`0x003029DC`（`#0x19000000`）、
  `0x002D49BC`（接在 VRAM 判断后面的链式结束地址判断），报告里列为"未处理"。遇到实际问题再加规则。
- 影响：GPU 侧拿到的物理地址（VirtToPhys）现在是宿主地址加偏移，M3 实现 PICA 命令时要换算回来。

## D14 M3 的呈现与输入默认值（2026-12-12，自定，可调整）

- 横屏：窗口按 SDK 的 `prefer_landscape` 申请横屏。EKA2L1 的 808 上 Avkon 没有切换，窗口保持 360×640；
  这时顶屏转 90° 铺满（横握手机、顶部朝左），窗口变成横屏后自动按正常方向显示。顶屏按 400:240 等比放大，
  下屏浮层按 320:240 等比放大居中，盖在顶屏上。
- 左软键（`EStdKeyDevice0`）切换下屏浮层；浮层显示时，落在浮层内的触摸映射到下屏 320×240 坐标。
- 默认键位（扫描码，适配 EKA2L1 键盘绑定和蓝牙键盘）：方向键 = 摇杆满偏（斜向按 √2 缩到圆周上）；
  OK/Enter/5 = A，1 = B，2 = X，3 = Y，4 = L，6 = R，0 或右软键 = START，`*`/`#` = SELECT，
  7/8/9 = 十字键左/上/右，拨号/挂机键 = 十字键下/上。808 真机没有键盘，触屏虚拟键留到后面。
- 软键盘小程序：不画界面，直接以最右边的按钮确认并返回默认名字 `Link`（受 `max_text_length` 限制）。
  需要文字回调的用法遇到时报错退出。

## D15 开发迁到 Mac（2026-12-12，用户决定）

- 服务器 2 核 2GB，构建和模拟都太慢。runtime 改在 Mac 上用 symbian-platform 0.3.3（macOS arm64）构建，
  在 iOS 模拟器里的 EKA2L1（Release，打上补丁 0004、0005）上运行，控制 API 端口 8765。
- 用户确认 Mac 是自己的机器，游戏数据可以放在 `~/Developer/oot3d-local`，其余版权隔离规则不变。
- 布局和流程见 `docs/handoff-mac.md`；脚本通过 `scripts/platform.sh` 同时支持两台主机。

## D16 DevSound 首次播放和水位调节（2026-12-12）

- Mac dynarmic 旧版长测在第 2048 到 11264 个缓冲区之间没有新增欠载或溢出，
  第 3072 个缓冲区的水位已从 14176 回落到 8443 帧。保留 ±0.5% 调节和 4096 帧余量。
- 首次达到目标水位之前输出静音，单列 priming 回调数。开始消费后不再预缓冲，
  每个未填满的缓冲区仍记一次欠载。预缓冲会延后首次播放，时间取决于设备请求和生产速度。
- 16 kHz 回退路径的步长大于 2，累积相位后一次可能要消费 3 帧。
  插值前同时检查可读帧数和本次消费量，避免无符号水位下溢。

## D17 DSP 中断与设备时钟（2026-12-12）

- DevSound 在首个非零混音块到来时启动，初始化期间保留该块和后续样本。dump_audio 仍记录启动静音。
- 混音线程用 RMutex::Poll 尝试发送中断，忙时保留一个待发事件，下一轮重试。
  事件本来就会合并。注册、释放和发信号仍在内核锁内进行，只有 KErrTimedOut 允许重试。
- 水位上限取 24576 帧和一次请求折合的源帧数加两份 4096 帧余量中的较大值（最多 32256）。达到上限时暂停推进 DSP 时间，继续重试待发中断。
  只靠 ±0.5% 调速无法处理设备初始化期间的长停顿。约 0.5 秒的保护期曾造成过早恢复和 136 次溢出，
  改为约 5 秒后报告停顿并恢复自由运行，避免设备故障永久挂住客体。设备停顿时 DSP 计时可能变慢。

## D18 DSP 中断排队（取代 D17 中的 Poll，2026-12-12）

- dyncom 下 Poll 会长时间得不到锁。pad 4 的 VBlank 从 300 到 900 时，混音从 8133
  增至 26775 次，中断数始终为 132，客体提交计数也没变化。不能依赖再次尝试的机会。
- 改用独立 dsp-irq 线程持锁发送中断，dsp-frame 用信号量唤醒它，排队期间最多保留一个待发事件。
  在取得内核锁后清除 pending 并检查设备和事件注册状态。混音线程不等内核锁。
- 追赶时间超过 64 帧时保留最后 64 帧，在高水位提前结束。每 300 VBlank 打印混音和实际发信号次数、
  两个区的帧序号、当前阶段和时钟跳帧数，方便区分客体停止提交、设备欠载和中断饥饿。

## D19 音频热循环定点化（2026-12-12）

- Mac SDK 的 SymbianGraphics.cmake 拒绝图形应用使用 -mfpu=vfp。保留 SDK 默认软件浮点 ABI，
  为音频和主要像素处理文件追加 -O2，保留原生 leave 支持。编译数据库确认末尾选项为 -O2。
- 混音源与输出设备的线性插值共享 24 位小数相位，乘加用 64 位，除法向零截断。
  每个源的速率在配置变化时转换，设备速率每次回调换算一次，避免逐样本的软件浮点。
- 在 DevSound 提交之前统计各声道跨缓冲区相邻样本的平均绝对差，用缓冲区内头两个样本作对照。
  统计只能排查部分不连续，不能代表系统音量、实际听感或游戏音效时序。

## D20 修复 SDK FPU profile 缓存刷新（2026-12-12）

- 直接传 `-mfpu=vfp` 会被 graphics 校验拒绝，这是正确行为。ARMv6 VFPv2 必须通过
  `SYMBIAN_TARGET_FPU=vfpv2`，工具链生成 `-mfpu=vfpv2 -mfloat-abi=softfp`。
- 原问题是已有 CMake build tree 切换 profile 时，`CMAKE_*_FLAGS` 缓存保留旧浮点参数。
  工具链现在只刷新 SDK-owned flags，不覆盖用户追加选项。往返测试和 graphics 测试共 30 项通过。
- runtime 采用 vfpv2 preset，音频和渲染热点追加 `-O2`，VFP 源文件追加 `-marm`。
  VFPv2 dynarmic 复测达到 900 VBlank / 376 帧，前 384 DevSound 回调为 0/0。

## D21 AQEW 分场景测试存档（2026-12-12，用户允许修改测试副本）

- 只用本机 AQEW 已有存档。先备份整个 save 目录，复制游戏内实际保存的森林进度，再生成德库树内部和成年两份测试数据。
  测试跳过部分剧情，进入场景、移动、暂停、切换道具、保存和重启读取仍由游戏执行。测试后恢复原目录并逐文件比对。
- AQEW 的槽文件为 0x14DC 字节，校验字段在 0x14D8。先将其小端半字清零，再按初值 0、多项式 0xA001
  处理全文件，结果写回该半字。用原档和多次游戏内保存的文件交叉验证。
- +0 和 +4 为入口和年龄，小端 32 位，+0x7E 是保存场景号。德库树内部入口和场景均为 0，年龄 1。
  成年档年龄 0，户外场景 0x55。AQEW 0x137B4C 附近的读档逻辑会重选出生点，成年档从时光神殿出发，
  需实际经过城邑和城门进入平原（场景 0x51）。+0x9E 和 +0x9F 放入两种瓶子，+0x83 和 +0x87
  分别核对游戏存回的道具和物品栏索引。所有原始文件、场景副本、画面和程序源码留在本机隔离目录。

## D22 横屏触屏操作（2026-12-12）

- 横屏逻辑坐标为 640×360，窗口横竖变换与画面一致。摇杆中心固定，8 像素径向死区，55 像素满量程，
  最大模长 154。摇杆和十字键各捕获一个触点，按键按触点取并集，允许滑到相邻按键。松手回中，
  切屏、收起、失焦或窗口变化时取消触点。虚拟输入按一次原子写发布给 HID，实体键的释放不影响其他触点。
- 左下切换下屏，右下眼睛收起或恢复，其余操作见 README。下屏模式把 A/B、Start/Select 放到两侧留白，
  中间完整保留 320×240 的游戏触摸面。按键形状与字母在初始化时生成 RGBA4 图集，复用合成程序，一次绘制。

## D23 M3 程序覆盖与 PICA 扩展（2026-12-12）

- 以每次启动的连续 gpu program 日志和同一套生成器的导出目录核对。程序键包含着色器控制位，
  查找表数据、灯光坐标和颜色保持动态。变更键结构后另存新批次。严格校验每个文件，额外检查空目录、
  缺阶段、日志序号跳号及同名不同源码。历史证据只代表各自版本。
- 根据 [PICA 寄存器说明](https://docs.mikage.app/GPU/Internal_Registers/) 和
  [着色器指令集](https://3dbrew.org/wiki/Shader_Instruction_Set) 实现光照、立方体贴图和固定输入几何着色器。
  片元 uniform 预算有限，24 组光照 LUT 和动态参数使用 256×32 RGBA8 纹理，灯数在生成时展开。
  单元 0 的立方体贴图分六面独立检查更新。GLES2 无几何阶段，按需在 CPU 执行 VS 和 GS，再交回现有
  outmap 和 TEV。普通绘制仍走原来的 GPU 顶点转译。
- mode 1 使用线性雾，mode 5 使用雾表，mode 7 只实现密度、衰减和颜色表的单遍近似。
  未复现硬件的多遍气体累积、光照及反馈。可变输入和细分几何程序缺 AQEW 样本，明确报错中止。
  这些扩展的合成单测和 AQEW 场景门禁分开记录。

## D24 音频欠载与线程优先级（2026-12-12）

- 游戏、GPU、混音和 DevSound 回调原先都可能在 EPriorityMore 排队。dyncom 的读档转场有连续设备
  请求，混音线程有时尚未退出临界区。将 dsp-frame 单独升到 EPriorityMuchMore。
  每次唤醒的正常预算为 160 对采样，追赶上限 64 帧，保持高水位节流和独立中断线程。
- 环形缓冲按 128 对采样发布消费游标。播放开始后若可读量低于两次请求，在设备线程尝试补足，
  混音锁最多等 4889 µs，持锁后重新核对缺口，至多混 64 帧。计入下一次时钟结算，
  不在回调中取客体内核锁。dump_audio 依赖文件服务的线程归属，打开时停用回调补帧。
  若仍缺采样，保留欠载计数，缺口两端各用至多 64 帧渐变，限制电平突变。
- 采样统计和听感验收分开。既要看 underruns 和 overruns，也要看 priming、锁超时、时钟跳帧、
  VBlank、实际绘制帧数和中断进度。采样连续不能证明真机输出延迟或混响正确。

## D25 真机试用包与兼容目标（2026-12-12）

- 用户要求在 Nokia 808 听验。沿用 runtime 的 UID、SID 和注册资源，版本 0.4.1，自签名，游戏数据与 SISX 分开。
  本次是 M4 验收构建。M5 的崩溃记录、缓存、统计与发布验收仍依赖 M4 听验。
- 本机 RM-807 的 `Z:\system\install\` 下，Series60v5.2.sis、Series60v5.3.sis、productid.sis
  在偏移 24 的小端 UID 分别为 0x20022E6D、0x2003A678、0x2003AB64。三者写入
  SISPrerequisites 的 target devices，最低版本 0.0.0，普通软件依赖仍为空。仅承诺 808 上的验收范围。
  另对照了 [NokiaPort 的 UID 表](https://nokiaport.de/forum/archive/index.php/thread-9401.html)。
- 当前 SDK 固定生成空目标列表，内建签名器要求输入等于其规范重建结果。由 `scripts/phone_build.sh`
  先调用 SDK 制包，`tools/phone_sis.py` 只接受本项目当前 UID、未压缩且无签名的控制器。
  签名内容从 SISInfo 开始，到 SISInstallBlock 结束。复算两项 CRC 后重新解析，用本机证书验签，
  将设备表和签名还原后与原始包逐字节比较。密钥放在 SDK 的私有身份目录，不进入项目和交付物。

## D26 音量键和 DSP 效果（2026-12-12）

- DevSound 线程在活动调度器上接收 RemCon Core 音量事件。窗口扫描码 EStdKeyIncVolume 和
  EStdKeyDecVolume 也能调节。跨来源同向 120 ms 内只计一次，失焦停止响应。十档加静音，
  进程启动时 6/10，映射到 MaxVolume，DevSound 只在所属线程设置音量。顶部音量条显示约 1.4 秒。
- [DSP 共享内存资料](https://3dbrew.org/wiki/DSP_Memory_Region) 描述两路梳状滤波与全通滤波。
  AQEW 标题实际启用双声道，五个延迟长度为 12、20、19、23、13 个 160 样本帧，
  早期和后期增益 76、51，梳状系数 109、105，全通系数 64，单极滤波系数 76、51。
  按 Q7 处理，在独立的左右声道延迟线上保留尾音。每路混响最多 32 帧，单独的延迟效果最多 128 帧。
  两组总计 360 KiB，放在 DSP 核心堆内，回调时不分配。超限长度记录日志并禁用该效果。
- [libctru 的采样率分档](https://github.com/devkitPro/libctru/blob/master/libctru/source/ndsp/ndsp-channel.c#L347-L359)
  与本机出现的表号相符。三套 64 相四抽头滤波器按表号设置低通强度，保持直流增益。软削波在满幅的
  75% 起用二次曲线压峰。混响、削波和多相插值是可测的近似，未经原机逐采样比对。

## D27 SaveData 仅使用应用私有目录（2026-12-12，用户确认）

- 按用户最新要求修订 SPEC M4 第 2 项。向 RFs 查询当前进程的 PrivatePath，在 E 盘使用
  CreatePrivatePath，在其下创建 `save\`。当前路径为 `E:\Private\E56EBA06\save\`。
  仅当目录不存在时返回未格式化，权限错误和同名非目录立即报告。程序没有旧存档路径、迁移或回退逻辑。
- `scripts/stage_drive.sh` 只准备资源和配置，首次格式化由游戏发起。测试前备份目录，测试后在模拟器
  的私有路径还原两槽及 system.dat。真机包不含存档。配置和游戏文件继续从 `E:\oot3d\` 读取。

## D28 下屏精灵的零乘法（2026-12-12）

- AQEW 下屏顶点程序对负零取倒数，随后 MUL 同一零分量，常规浮点乘法得到 NaN，经过乘加与投影污染整个位置。前期改变剔除、深度及片元颜色不能恢复已丢失的顶点。
- 对 VS 生成的 MUL 和 CPU 几何路径的 MUL 按分量处理，任一乘数为零则结果为零。保留倒数和其他运算语义。用捕获的绘制批次回放和相同测试档验证。

## D29 按链接后的活跃数组长度上传常量（2026-12-12）

- 首次绘制时 EKA2L1 报告 u_const 长度 1，调用 glUniform4fv 上传 6 个元素返回 0x0502。模拟器的 set_uniform_data 对长度 1 且 count 大于 1 的情况明确返回 GL_INVALID_OPERATION。不能由此推断真机驱动行为。
- 链接后只查询一次活跃 uniform，兼容数组名带或不带 [0]，将 c、u_const、u_border 的上传数限制在活跃长度和源数组长度以内。检查包实测错误消失，首次绘制及 glFinish 完成。

## D30 保留单窗口 EGL，省去初始全黑上屏上传（2026-12-12）

- Symbian^3 的 [ScreenPlay](https://devlib.symbian.slions.net/s3/GUID-D93978BE-11A3-5CE3-B110-1DEAA5AD566C.html) 已负责窗口合成。SDK 的 gles_window_context.cc 使用 eglCreateWindowSurface 和 eglSwapBuffers。继续在同一 EGL 窗口画上下屏和按键，每次 Present 交换一次。单独建合成层仍需处理客体像素格式与方向。
- 延迟创建软件上传纹理。上屏尚无上传纹理、RGB8 紧密排列且所有字节为零时，直接沿用黑色清屏。下屏可能覆盖已有内容，不能照搬。保留 GPU 纹理别名路径。
- WaitSynchronizationN 在锁内验证所有句柄后逐项持有引用，返回时在锁内释放。Sleep 期间会释放内核锁，不能假定句柄仍打开。独立修复对象生存期，不据此归因真机关机。

## D31 分开验证首次显示前的停机和检查进程退出后的残屏（2026-12-12）

- 11、18 成功路径在 gpu::Draw 入口直接 Kill，绕过 GPU 线程局部变量析构。SDK 的 GlesWindowContext::Close 会解绑并销毁上下文和表面，WindowSurface::Close 会取消请求并关闭窗口、窗口组和会话。先显式走完这两步再结束诊断进程。该改动只覆盖退出阶段，不能解释缺少 PASS 的关机记录。
- 先用无窗口探针保留软件传输、线程、DSP、HID 与命令解析，再用带窗口探针检查收尾。两版均在地址仲裁时检查 4 字节对齐及客体镜像、已分配堆或线程槽范围。未覆盖所有合法共享映射，超出范围只说明需要核对，不能认定为系统内存写坏。仅限检查包。

## D32 先读取当前开机保留的故障信息（2026-12-12）

- 19 无窗口依旧关机。真机与模拟器首次 arb8 均为类型 1，地址相对镜像起点 +0x4be808，值 -1。arb8_sleep 在 Sleep 前写出，无法判定是否已进入或离开等待。先保留系统证据，不要求用户重复触发。
- 公开 Symbian 内核 [sutils.cpp](https://github.com/SymbianSource/oss.FCL.sf.os.kernelhwsrv/blob/master/kernel/eka/kernel/sutils.cpp#L2604-L2615) 提供启动原因、内核故障码和异常编号。非系统异常的 K::DoFault 还会在异常信息中保存最多 8 字节类别。仅在明确的内核故障且非系统异常时尝试读类别。UserHal 是旧接口，实际支持程度以真机状态码为准。
- [userhal.cpp](https://github.com/SymbianSource/oss.FCL.sf.os.kernelhwsrv/blob/master/halservices/hal/src/userhal.cpp#L75-L109) 将掉电和暖复位都归入 Warm，因此同时保留原始值。[ARM 启动代码](https://github.com/SymbianSource/oss.FCL.sf.os.kernelhwsrv/blob/master/kernel/eka/kernel/arm/cinit.cpp#L89-L95) 在保留信息校验失败时会改为 ColdReset。冷启动、零值或不支持均不能排除前次系统故障。
- [crashread](https://github.com/SymbianSource/oss.FCL.sf.os.kernelhwsrv/blob/master/kerneltest/e32utils/crashread/crashread.cpp#L231-L246) 是参考导出工具，无法据此确认 RM-807 自动导出。仅读系统盘根目录三种导出文件的元数据，不访问原始分区。

## D33 单独验证唤醒范围对启动的影响（2026-12-12）

- Check19 中的 arb8_sleep 早于真正阻塞。Check21 的独立信号量还会通知所有等待者，不能区分同步原语与广播范围。Check24 仅在独立检查项目中修改，保留 Check19 无窗口、DSP、HID 和首次绘制入口停机条件。模拟器同一二进制分别选共享条件变量广播、每线程信号量群发、每线程信号量按条件通知，真机包固定第三种。
- 在 HLE 锁内登记等待对象与 any/all 条件；地址仲裁须由对应的 signal 选中。等待者重新拿锁后仍按原规则复查并获取对象。超时与通知重叠时回收多余的信号。只读就绪检查不会消费事件。每次非超时等待返回后统计该时刻条件是否满足；并发竞争也可能导致条件重新变为假，故不把计数等同于错误数。
- 模拟器可验证是否减少无关唤醒，不能验证硬件停机机制。暂不合入正式 runtime。即使 808 单次 PASS 也只能证明越过该次启动检查点。

## D34 单独检查线程 8 仲裁日志对调度的影响（2026-12-12）

- Check24 真机逐条写入并 Flush 的 arb8_selected_by 占 355/518 行，发生在持有 HLE 锁且尚未置位 arbiter_woken 时。模拟器三次只有 19–22 行。真机首个 dsp::DSP 19 之前已有 27 次选中，移除重复刷盘有助于降低对 19 版失效区间的干扰。
- Check25 保留无窗口、定向唤醒和首次等待检查点。仅把该重复日志改为内存计数，到首次绘制请求后汇总，另记系统 tick 差值。保留其他检查点意味着依然存在时序扰动。没有切回已触发关机的旧广播实现。

## D35 将定向唤醒用于完整试用包 0.4.2（2026-12-12）

- 808 的 24、25 与恢复窗口及首次游戏绘制的 26 各有一次 PASS。按用户要求提供完整包；保留游戏 UID、私有存档路径、四个数据文件和 VFPv2 构建。沿用 D33 的独立信号量，抽取 ReadyIndex 供通知者和等待者共同判定 any/all。未带入诊断停止点、测试地址白名单或逐阶段落盘。覆盖安装还需真机确认。
- Check26 的 present_end 位于 first_draw_request 之前。Check27 在 GPU 线程为渲染目标到显示缓冲区的传输记录累计绘制次数。使用对应上屏纹理且计数递增的交换才计入三次门限。该证据不能确认像素内容，也不代表连续运行稳定。

## D36 首屏计时与 808 绘制错误对照（2026-12-12）

- Check27 两次在第二个程序链接完成后绘制检查得到 GL_OUT_OF_MEMORY。日志无焦点事件，不能判定前后台状态或关联整机关机。用模拟器同序列对应的程序键 650f3857a005397d 做实验，仅此程序复用 CPU 顶点解释器和直通着色器，保留 GL 错误检查。真机尚未确认命中或错误来源。
- 图形初始化与镜像读取并行，进入客体前等待就绪。34442 项重定位分批从 256 增至 4096 项，用静态缓冲区避免增加栈深。启动相关文件启用 -O2。单独记录控件、游戏加载图案和开场场景，避免用提前绘制的控件代替游戏首帧。默认游戏音量改为 2/10。

## D37 分开检验应用堆与 GPU 常量压力

- 808 Check27 的 glGetError 在绘制前无错误、返回后为 1285。无法据此区分应用堆、驱动内部资源和显存，也不能推断整机关机原因。Check27 原始 EXE 的 E32 偏移 60 为 1048576。CMake 虽设 SYMBIAN_HEAP_MAX 8388608，当前 symbian app build 的 Python 导入转换接口没有传入进程内存参数。phone_build.sh 在打包前单独生成手机 EXE，按本机 SDK e32.cc 的 HeaderCrc 校验并更新堆上限和 CRC，用 SDK 复检，保留构建原件。
- Check30 从 Check27 仅改日志标识、包版本与堆上限。优先收集其前台结果。Check29 是另一项内部实验，保持 1 MiB 并用紧凑常量，模拟器上第二个程序为 29 个 vec4，4 顶点，最大索引 3。模拟器对 GL_MAX_VERTEX_UNIFORM_VECTORS 返回 INVALID_ENUM，独立记录，不可当作上限为零。Available 仅反映当前堆空闲，不代表可扩展上限。
- 0.4.4 撤掉 D36 启动程序 CPU 特例。直接寻址的顶点常量按引用重排，间接寻址保留 96 个槽。结合 8 MiB 堆上限交付，不能单凭完整包区分变量。

## D38 播放启动时保持用户音量

- 0.4.3 和 0.4.4 先写 2/10，随后本机 SDK cmake/guest_pcm16.cc 的 StartPcm16 先 SetVolume(MaxVolume()) 再 PlayInitL。旧日志只打印应用请求，缓存命中使缓冲区回调无法纠正覆盖。0.4.5 在音频线程用 TRAPD 直接调用 PlayInitL，首播与 KErrUnderflow 恢复都在启动前及下一缓冲区重设当前档位，用 Volume() 回读。未更改其他应用的 SDK 默认行为。
- 正式试用版暂保留 8 MiB 原生堆上限以便和 Check30 对照。原生堆与 hle/memory.cpp 单独的两块 RChunk 不同，后两者各保留 128 MiB 地址空间，Check27 日志记录启动分别成功提交 27、37 MiB。没有证据支持把原生堆继续扩大至 256 MiB。

## D39 128 MiB 原生堆上限实验

- 808 的 Check30 将原生堆上限从 1 提到 8 MiB 后仍在列表 4 报 1285。按用户指定，Check31 与 0.4.6 直接将 E32 堆上限改为 134217728，最小值仍为 4096。客体内存窗口不变。Check31 保留 Check30 原 GPU 程序，对前四次绘制增加序号、程序匹配、顶点、索引、常量槽及 User::Heap() 统计。0.4.6 继续采用紧凑常量，不能与 Check30 单变量比较。
- RM-807 模拟器安装的 Check31 EXE 与包内一致，但 MaxLength() 为 142606336，比 EXE 设定多 8 MiB。差异原因待确认，不能把它解释为实际消耗，也不能据此推断手机上的可用显存。

## D40 第二次索引绘制的常量布局对照

- 真机 Check31 对应的 EXE 上限 128 MiB，User::Heap().MaxLength() 与模拟器同为 136 MiB。Check27、30、31 三档均在列表 4 返回 1285，继续扩大原生堆缺少依据。两次绘制前的堆读数相同，不能据此判断驱动内部或图形内存状态。
- Check32 沿用 Check31 的 128 MiB、绘制序列、索引格式和 GPU 路径，仅对程序键 650f3857a005397d 重排直接寻址的常量，记录 vs_slots 和 active_slots。第一程序仍声明 96 槽，第二程序 29 槽。0.4.6 已对所有适用程序重排，不能作为单变量对照。

## D41 BCM2763 与第二次绘制对照（2026-12-13）

- 本机 RM-807 的 Z:/resource/versions/sw.txt 标识 113.010.1508，Z:/vlls/bcm2763c1/ 和 Sys/Bin 下 libEGL.dll、libGLESv2.dll、khegl_ldd.ldd、vchi.dll 可见。仅核对版本文本、文件清单和配置，未逆向。EKA2L1 config.yml 启用 enable-hw-gles1，src/emu/dispatch/src/libraries/register.cpp 接管 EGL/GLES2。模拟器自报 POWERVR EKA2L1，不能用来测 808 的 GPU 上限。
- [808 拆机](https://evertiq.com/news/22542)列出 BCM2763。[Broadcom 产品页](https://www.broadcom.com/products/broadband/reference-design/bcm2763)的 1080p 渲染能力不提供着色器长度保证。[VideoCore IV 架构手册](https://docs.broadcom.com/doc/12358545)第 17、22 页分别描述 QPU 寄存器和 uniform 流。架构资料不足以推算 Nokia 驱动可编译的分支数，GLSL 源码大小也不等于机器码资源用量。
- Check32 已确认在 29 槽下复现。$PHONE/zfixed-shaders 中两程序原始顶点源码分别有 2、44 处 if，片元源码分别有 0、1 次 texture2D。Check33 在第二次索引绘制前先 glFinish，再以同一片元着色器、纹理、顶点绑定和索引执行短顶点程序，关闭颜色、深度和模板写入，完成后恢复原状态执行原绘制。不计入原绘制次数。额外链接、同步、写掩码和顶点覆盖范围都可能影响结果，短程序成功也不能单独证明寄存器耗尽。上限查询 -1280 表示不支持该枚举，绘制错误仍立即停止。

## D42 按绘制常量拆分启动顶点程序（2026-12-13）

- Check33 真机原绘制前同步、控制绘制及同步均成功，恢复原程序后 GL 1285。短程序还改变了写掩码和覆盖范围，不能只凭该结果认定寄存器耗尽。真机 128 个顶点 uniform 向量是接口上限，29 个 c 槽和 u_depth 在范围内。
- AQEW 程序键 650f3857a005397d 的两个外层分支依次比较 c89.w 与 c93.x、c93.y，相等时优先前者。两项条件只依赖整次绘制共享的值。按三种路径分别生成 GLSL 和缓存程序，保留分支内计算、顶点和纹理输入、写掩码及索引绘制。其他键继续动态翻译。Check34 基于 Check32，删除 Check33 对照绘制，第二次真实绘制后加入 glFinish。完整包 0.4.7 不加此同步。

## D43 按指令识别开场顶点分支并延长探针（2026-12-13）

- 用户报告 0.4.7 真机加载三角形旋转几次后卡死闪退，未到标题。Check34 只覆盖前三次上屏。模拟器中序号 3 及后续多组长程序也有 D42 的选择结构，不能用单一着色器键覆盖。尚无本次真机错误码，不能认定又是 GL 1285。
- HasVertexSelector 核对起始 MOV、CMP、外层与内层 IFC 的寄存器、分量、取反、比较方式与寻址，跳过 NOP。只对符合条件的程序按当次 uniform 选择路径，并把路径加入缓存键。其余保留动态执行，不做 CPU 顶点回退。单元测试覆盖相符、取反、相对寻址及不同条件。
- Check35 保留真实 GPU 绘制，每个新程序首次绘制后同步，记录编号、键、路径、源码大小与完成标记，GL 失败另记程序及绘制序号。同步和刷盘会改变时序。45 次上屏的内部版尚未覆盖首次音频回调，交付版扩至 120 次、180 秒超时，并使用与完整包相同的 DevSound 启动音量修复。

## D44 分开验证资源声明、驱动链接与真实绘制（2026-12-13）

- 808 Check33 的 Broadcom VideoCore IV HW 报告 ES 2.0 / GLSL ES 1.00，顶点和片元 uniform 各 128 向量、varying 8 向量、属性和片元纹理单元各 8、二维纹理边长 2048。接口没有给出可移植的分支数或相对寻址次数上限。不能用剩余显存推导链接成功，也不能把 link status 失败解释为 GL_OUT_OF_MEMORY。
- 对四个已比对过的蒙皮程序键，根据本次 uniform 折叠已识别的比较，决策位进入程序缓存键。顶点变换仍由 GPU 执行。程序 13 从 d39e1859cd2ffc1e 到 d6eb3fe8041ca098，顶点源码 12969 → 6932 字节、if 23 → 0、相对访问 24 → 12。尚未在真机判定具体是哪项变化有效。
- GPU Batch 1 只测成对编译、链接和释放。按源码对 SHA-256 去重，优先当前版本。真机结果只能用于相同驱动和同一批次，日志没有清单哈希，需保留对应安装包。tools/shader_preflight.py 固定第一批清单摘要，默认核对真机 renderer，拒绝残缺记录。声明预算按当前生成器逐项保守估算，未扣除优化和打包。匹配到失败、未知或超预算时返回非零。驱动可能延后到绘制时分配资源，仍需 Check36。负数能力值代表查询错误。

## D45 分离源码访问次数与驱动链接结果（2026-12-13）

- [VideoCore IV 手册第 14 页](https://docs.broadcom.com/doc/12358545)说明 TMU 可读通用内存，非索引 uniform 可以走流式读取。[GLSL ES 1.00 附录 A](https://registry.khronos.org/OpenGL/specs/es/2.0/GLSL_ES_Specification_1.00.pdf)要求支持顶点 uniform 数组动态索引。两者均未给出 808 编译器的访问次数上限。不能据此认定每一处索引对应一条 TMU 指令。
- GPU Limits 在同一上下文按序独立编译链接，逐个扫描代替假设结果单调。合成用例将所有分量累积进 gl_Position，源码引用可能仍被编译器合并。静态组声明 128，动态默认声明 96，容量组固定 12/15 次访问并改变声明长度。重复组与缓存组只在读取表达式上变化。报告保留每个用例结果，源码完全相同但结果不同会提示。
- 交付前六例依次为 Batch 1 第 9、10、22 组与各自的矩阵复用版本。仅在已知样本中验证同一标量复制到两个地址分量后，按骨骼复用三行。不改游戏运行时，待 808 对照。探针不绘制测试程序，PASS 表示流程完整，允许部分程序被拒。

## D46 808 动态 uniform 读取预警与骨骼矩阵复用（2026-12-13）

GPU Limits 1 真机 400 组全部完成。合成 vec4 在 15/16、vec3 在 21/22、vec2 在 31/32 发生通过到拒绝的变化，float 测到 32 均通过。与 63 个动态标量分量预算相符，不能推广成硬件绝对限制。索引来自 uniform、计算结果和重复地址的 vec4 都从 16 起失败，显式缓存后 32 次使用通过。静态 1–128、容量对照全通过。当前生成器使用 vec4，预检从 16 起提示，未知哈希仍单独提示。
仅对已启用 skin 决策的程序在生成后匹配连续代码，要求骨骼索引复制同一个分量、地址赋值和两组三行点积均匹配，复用局部 vec4。按逆序编号保持与实测源码一致。生成格式变化可能让匹配失效，测试覆盖非同分量及错行拒绝优化。

## D47 按已核对的顶点源码识别蒙皮，跟踪选档后进度（2026-12-13）

- Check37 程序 13 首绘返回 1285，Check36 同键 12 次动态读取曾完成首绘。保留 12 次路径，仅在至少 16 次时复用矩阵。不能据此判定额外局部变量导致 1285。
- 完整包 0.4.10 能建档，用户报告点入后卡死。模拟器读档后发现新组合 979e51cd47e8e78e，顶点源码与已知被拒的 d39e1859cd2ffc1e 完全相同，片元不同。缓存首次未命中时按 12969 字节和 FNV 识别已核对的顶点源码，记录组合键，后续按 skin.bits 选择程序。生成器更改格式后要复查指纹。
- Check38 是同 UID 完整包，基于 runtime 加 $PHONE/check38/check38.patch 的记录逻辑。每 2 秒独立采样，首绘前后及上屏后记录 GL 错误，无额外 glFinish，不因单次 GL 错误主动终止，原有 Fatal 保留。phase 0 空闲，1 命令列表，2 生成与编译，3 链接及查询，4 设置状态，5 绘制，6 合成，7 换帧。计数为跨线程近似快照。诊断期间按启动覆盖 E:\ootcheck38.txt，日志有时序开销。

## D48 退出请求、开场负载和隔离性能采样（2026-12-13）

- [BCM2763 真机记录](bcm2763.md)区分 GLSL 链接预算与执行时性能。用户反馈 Check38 开场低帧、系统慢且无法退出。尚无该版真机日志。SDK cpp/symbian/api/display/window_surface.cc 将关停事件转换为 kCloseRequested，原 GPU 循环未处理。现在沿用 ExitProcess 的进程退出路径，每批最多处理 8 条命令后轮询窗口，队列未排空时不提前上屏。长时间阻塞在单次驱动调用时仍无法轮询。关闭前应先在游戏中保存。
- Check38 每个程序在编译和首绘时各同步写并 Flush 一行，存档操作也同步记录。0.4.12 移除诊断版路径。按完整源码、阶段缓存已编译对象，每个程序仍独立链接。同一纹理若滤波、环绕参数未变，跳过四次重复设置，保留内容校验及上传。缓存消耗额外主机内存以保留唯一源码。
- Check39 独立 UID，60 秒独立线程请求退出，触屏、失焦和关闭请求也退出。仅用于观察开场。每 3 秒独立线程写汇总，时间单位为微秒。commands 包含 setup，setup 包含 compile 和 link，不能相加；计时覆盖 API 调用的墙钟时间，非 GPU 硬件计数。首次绘制和每次上屏不同，帧数指 Swap 返回。采样跨线程，区间边界有偏差；时钟变化会影响统计。系统或驱动整体无响应时自动退出无保证。

## D49 Check39 计时盲区与首次 GL 错误停止（2026-12-13）

- Check39 的 phase 5 覆盖 Swap 及其后的 glGetError，swap_us 在查询前截止。不能将 phase 5 全部计作换帧，也不能用 glGetError 返回时刻断言哪条命令失败。错误字段统计非零次数，仅 first_error 存第一个错误码。[GL_OUT_OF_MEMORY 发生后 GL 状态未定义](https://docs.gl/es2/glGetError)，工作树版在合成前、换帧后检查并调用 Fatal，避免持续提交。已发的 0.4.12 没有此保护。
- Check40 以 Check39 为底，首次使用程序绘制前后、合成前后、交换后分别测错误查询耗时，任何 GL 错误即记 stop 并退出。阶段 5 交换，6 合成前检查，7 合成后检查，8 等待工作，9 交换后检查，10/12 首绘前后检查，11 首绘或普通绘制，13 输入轮询。客体 SVC 包含 0x28 时钟、0x32 IPC、0x25 等待。locks 是 HLE 全局锁次数，耗时每 32 次抽一次。polls 包含无事件轮询，wakes 含超时，以上都不是 Symbian 内核调用总数。GPU 线程 CPU 时间每 8 帧查询，模拟器初值异常，仅比较有效差值。

## D50 Check40 真机绘制首错定位与 GPU Draw 隔离验证（2026-12-13）

- 真机 Check40 于 12.782250 秒、第 21 帧、第 174 次绘制停在程序 14（`5433c9eb2daf5173`）`phase 12`（首次绘制后 `glGetError`），返回 `err=1285`（`GL_OUT_OF_MEMORY`）。前 14 个程序（含未走 `ReuseSkinRows`、12 次动态读取的程序 13 `d6eb3fe8041ca098`）全部通过链接与 `phase 12`；程序 14 是开场 23 个程序中唯一触发 `ReuseSkinRows` 的三骨骼蒙皮着色器（生成 9 个 `vec4 bone*row*` 局部变量，每块同时活跃 3 个）。结合 Check36/37 唯一代码差异仅在 `ReuseSkinRows` 且该次改造使程序 13 从首绘成功变为 `phase 12` 报 `1285`，真机证据指向 `ReuseSkinRows` 局部变量/寄存器布局触发驱动绘制期 `1285`，而非 HLE 锁或客体 SVC 饱和：`sampledLockUs` 在 37,865 次加锁（1,183 次抽样）中累计为 0，SVC 约 2,000 次/秒，GPU 线程前 11.25 秒 ARM CPU 仅 217,010 µs，`maxSwapUs=1000` µs。正常帧查询约 0.5 ms/次，而新增程序首绘查询 `maxQueryUs=86125` µs；尚不能由此断言 0.4.12 按 Start 后整机冻结同源，需先在独立探针证明可绘制写法后再改 `runtime/`。
- `GPU-Draw`（UID `0xe56eba09`，版本 0.5.0，60 秒看门狗）在同一上下文外先跑 32 组真实编译、链接、D29 活跃 uniform 截断、480×400 离屏 FBO 绘制与 `glFinish`+`glGetError`：先测合成控制、P13/P14 顺序单变量 `srow`（`interleave` / `direct` / `helper` / 局部作用域清理 / 4 骨骼与缩减 varying）及 `check38` 代表程序，最后放已知触发 `1285` 的 Check37/Check40 对照。只要某例返回非零 GL 错误，立即记录 `reset_ctx` 并关闭重建 `GlesWindowContext` 与离屏环境，避免后续测试受未定义上下文状态污染。

## D51 draw1 真机二分结论与 GPU-Draw 2 定位方案（2026-12-13）

- Nokia 808 `draw1` 实测 17/32 通过、15/32 在绘制期返回 `1285`（15 次 `reset_status 0` 均正常恢复且未污染后续用例）：全部 8 组合成对照及未做骨骼行复用的真实程序（`p13_orig`、`p15_orig`、`p42_orig`、`p45_orig`/`p45_clean`、`p07_orig`、`p19_orig`、`p31_orig`、`p47_orig`）均通过；而**全部 15 个对动态 `c[20 + a0.x]` 复用局部变量或参数传递的真实程序**（含体积和活跃变量均小于 `p13_orig` 的 `p13_clean`：5108 B、5 属性、6 次动态读取，1 次 `picaMul`）均在 `glDrawElements` 报 `1285`。由此排除了单纯着色器体积、寄存器总数、`picaMul`、全局临时变量、varying 数量或同时活跃三行作为独立触发原因。
- `GPU-Draw 2`（UID `0xe56eba09`，版本 0.6.0，26 组）分两部分：A 组（1–15）对 `p13_orig → p13_clean` 做单变量二分（仅去 `a0.y`、仅复用首行、仅复用首骨、零 varying 片元、在 `o0.x` 中保持 `r11` 活跃以验证 CS/VS 拆分、分拆动态 `cb[60]` 与静态 `cs[36]`、`idx` 临时下标、标量 `int ax`、`vec4` 点积、`fanout 1`、直接内联累加 `p13`）并从 `syn_1row_9` 正向追加 `varying` 与静态 `u[]` 复现；B 组（16–26）直接验证 P14 三骨骼与四骨骼的精确替代写法（CS 保留 `r11`、`cb`/`cs` 分组、两者组合、`vec4 cb[45]` + `vec3 cn[45]` + `vec4 cs[36]` 零复用、GLSL `for` 循环内联/复用/带动态 `break` 防展开、以及 15 次内联控制）。`draw.inc` 扩充 `cb`/`cs`/`cn` 的上传与 `GL_FLOAT_VEC3` 活跃长度截断。

## D52 draw2 真机定因与 cb[30]/cn[30]/cs 分拆蒙皮实现（2026-12-13）

- 真机 `draw2`（`$PHONE/draw2/phone.txt`，`draw_id 150050515`，26 例）实测 12/26 通过、14/26 失败（11 例绘制 `1285` 均正常重建上下文，3 例链接 `CUSTOM-8`）。二分与方案结论明确：
  - `b01`–`b05`、`b11`–`b15` 全部通过，`b06`–`b10` 全报 `1285`：只要在真实着色器中把同一动态 `vec4` 均匀变量读取复用给位置和法线（含 2 骨骼 `p13`、保持 `r11` 进坐标段、分拆数组、`int idx` 等），即触发 VideoCore IV 绘制期 `1285`；而仅复用 1 行/1 骨骼或 `fanout 1`、完全内联均可通过。
  - `s07`/`s09`/`s10` 全部 `for` 循环方案均被编译器展开，按 72 个动态标量在链接期被 `CUSTOM-8` 拒绝；`s01`–`s05`/`s08` 复用方案均报 `1285`；唯一通过链接和绘制（`result 0, gl_err 0`）的精确三骨骼方案是 **`s06_p14_vec3_norm`**：位置读 `vec4 cb[]`、法线读 `vec3 cn[]`、零局部变量复用，三骨骼共 9×4 + 9×3 = 63 个动态标量。
- 遍历 `game/romfs/` 的 `CmbVShader.shbin` 与全量 1,998 个 CMB（12,165 SEPD、12,679 PRMS）：全游戏仅 `CmbVShader` 使用 `MOVA`/相对寻址（`c[20..22 + a0.x/y]`），调色板 `uMatrixPallet` 声明为 `c[20..49]`（30 行即至多 10 块骨骼），所有 PRMS 实际最大骨骼数 `max_bone_cnt=10`；平滑蒙皮分布为 1 骨 11,679、2 骨 518、3 骨 475、4 骨仅 7 处（`zelda_boj`/`zelda_ec`/`zelda_fa`/`zelda_kw1`，其中 `kw1` 含 `w0=0` 顶点）。
- `runtime/src/gpu/vshader_trans.cpp` 保留 1/2 骨骼 `c[96]` 内联路径（含原 12,969 字节指纹与所有非高动态读取程序）；当 `skin.bits != 0` 且动态读取 ≥ 16 且整块匹配 3 或 4 骨骼直行模式时，启用 `SplitSkin` 分拆为 `uniform vec4 cb[30]`、`uniform vec3 cn[30]` 与紧缩静态 `uniform vec4 cs[S]`（要求 `61 + S <= 128`）：3 骨骼精确生成 9 `cb` + 9 `cn`；4 骨骼保留 12 `cb` 精确位置，并用无分支 `step`/`mix` 选出最大权重骨骼再读 3 次 `cn`（共 57 动态标量），避免 4 骨骼超出 63 标量或 4 个额外分支。同时对 `CleanBody` 仅在无非末尾 `return` 时内联 `main()`，去掉未读 `cc` 赋值、解包标量点积/倒数平方根，并按寄存器分量追踪 `inversesqrt`/`1.0 / ` 污染链路以对危险乘法保留 `picaMul`（保护 D28 与 `r11` 归一化）。`renderer.cpp` 同步扩充非 12,969 字节选择器程序的蒙皮触发、Active Uniform 的 `GL_FLOAT_VEC3` 截断与 `cb`/`cn`/`cs` 上传。
- `runtime/src/hle/svc_dispatch.cpp` 的 `Fatal` 在调用 `Panic` 前尽最大努力向 `E:\oot3d\fatal.txt` 写入一行错误摘要（使用本地 `RFs`/`RFile`，忽略错误），便于真机脱离控制台时排查异常停止；版本升至 `0.4.13`。

## D53 首个新程序绘制即刻 GL 检错、现场转储与干净退场（2026-12-13）

- 为避免 `1285`（`GL_OUT_OF_MEMORY`）等 GL 错误在真机继续提交渲染命令导致驱动/系统冻结（见 Check39 与 D49），且在不增加稳态帧开销的前提下拿到可定位现场，在 `0.4.14` 补齐三项保护：
  1. `renderer.cpp` 在每次首次使用新链接程序的绘制（`!p.tested`）前后立即执行 `glGetError()`（`first_draw_pre` / `first_draw_post`），并将着色器编译与链接失败统一接入 `GlAbortFn`（经 `CheckFrame` 仍覆盖稳态每帧合成前与交换后）。
  2. `gles2_backend.cpp` 的 `AbortOnGlError` 置位原子标志 `gAborting` 令后续 `Submit`/`Present` 直接返回以避免并发 `GPU queue full` 抢先 Panic；向 `E:\oot3d\fatal.txt` 刷新写入阶段、错误码、运行微秒、帧数、绘制序号、程序数、渲染目标、当前程序编号与键、`split_skin`/路径/蒙皮位/掩码/源码长度与动态读数、uniform 计数、`indexed`/`expanded_gs`/图元/顶点数与最大索引、目标宽高与格式、`User::Heap()` 统计及编译/链接日志；若命中刚编译的程序，独立写入 `E:\oot3d\fail_gl.vert` 与 `E:\oot3d\fail_gl.frag`。
  3. 写盘完成后由 GPU 线程显式调用 `gContext->Close()` 和 `gWindow->Close()` 销毁 EGL 上下文与窗口（在 `kCloseRequested` 路径亦先显式销毁），再调用 `RProcess().Kill(KErrGeneral)` 退出进程（`draw1`/`draw2` 在真机已 26 次实测 `1285` 后可干净销毁/重建），防止未清理的坏 GLES 上下文拖死手机系统。

## D54 对齐非三骨骼路径的顶点决定位特化与通用清理（2026-12-13）

- Nokia 808 实测 `OoT3D-0.4.14.sisx` 持续运行 136.5 秒 / 1,441 帧 / 69,973 次绘制 / 60 个程序未卡死系统，所有三骨骼 `SplitSkin` 程序通过；`AbortOnGlError` 在第 60 个程序（`program=59`、`key=9bf3771624460575`、`path=1`、`split=0`、`vs_dyn_reads=0`、`c[39]`、`vs_bytes=10546`、21 个 `if`、13 次 `picaMul`）的 `first_draw_post`  cleanly 捕获 `1285` 并写盘退出。原因在于此前 `renderer.cpp` 仅对 `path=3`（12,969 字节或动态读取 ≥ 16）启用 `SkinDecisions` 特化与 `CleanBody()`，而开启第二套纹理坐标 `v4` 后的 `path=1` 刚体与 `path=2` 单骨骼路径仍保留完整 21 个静态可折叠分支、多余 `picaMul`、`run()` 封装与全部 32 个未剪枝全局临时变量，超出 BCM2763 QPU 预算。
- 为保持三骨骼方案与 1/2 骨骼路径稳定，在 `vshader_trans.{h,cpp}` 与 `renderer.cpp` 做最小必要扩展并打包 `0.4.15`：
  1. 新增 `SkinDecisionMask(key, path)`：沿选定的 `VertexPath` 遍历字节码并记录该路径实际求值到的 `SkinDecisions` 决定位掩码（`0..16`），在未特化 `kIfc` 分支合并时保留未被两分支修改的 `moves_` 映射（使 `r2.z` 等连续加载寄存器跨分支保持已知）。
  2. `renderer.cpp` 在 `HasVertexSelector(vs)` 命中时即查/算 `gDecisionMasks[key]`，将 `SkinDecisions::From(state.uniforms).bits` 按 `(decision_mask | (1u << 17))` 掩码，并在 `TCj` 模式非 0 时清零未读的 UV 源选择位（`11 + 2*j .. 12 + 2*j`）以避免无用变体膨胀；同时移除旧的 `12969` 字节二次重翻特例。
  3. `Translator::Run()` 保持 `SplitSkin` 严格限于 `CountDynamicReads >= 16`（3/4 骨骼）；对所有其余 `skin_.bits != 0` 的特化程序（`path=1` 刚体、`path=2` 单骨骼、`path=3` 1/2 骨骼）统一运行 `CleanBody()`、未用属性/全局变量剪枝与 `main()` 内联，并在 `RewritePicaMulLine()` 危害源中补入 `log2(` 与 `exp2(`。

## D55 面向真机低帧与高等待比的同步消除、渲染减负与场景加载优化（2026-12-13）

- Nokia 808 实测 `0.4.15` 可连续游玩且画面良好，但帧数偏低（大场景转换与 3D 效果尤甚），且低帧时 CPU 占用仅约 50–60%。结合真机 Check39/Check40 数据（单次 `glGetError()` 稳态 ~0.5 ms、新程序首绘 ~86 ms、单核 ARM11 与 BCM2763 经 VCHI 异步协作），说明瓶颈主要在于稳态与新程序编译期的 CPU↔GPU 同步栅栏、2× 超采样上屏与隐藏下屏像素负载、每绘制雾贴图重分配、32 位纹理拷贝带宽、海量冗余 GLES 状态调用，以及无预读的 RomFS IPC 阻塞。`0.4.16` 在保持 D52/D54 已验 `vshader_trans.cpp` 顶点代码生成完全不变、并保留每条新链接程序 `first_draw_post` + `AbortOnGlError` 即刻保护的前提下，实施五组优化：
  1. **消除稳态同步阻塞与无效唤醒**：`gles2_backend.cpp` 删除每帧合成前 `CheckFrame("game draw")` 阻塞，将 `CheckFrame("present draw")` 降为每 32 帧检查一次（启动 `startup draw` 与每个新程序首次绘制 `first_draw_post` 保持每发必检，确保真机新着色器 `1285` 仍立即写盘退场；`renderer.cpp` 去掉仅多一次同步的 `first_draw_pre`）；新增 `gWorkPending` 合并同类项队列唤醒，批处理上限 `8` 升至 `32`，空闲等待 `4000` 升至 `8000` µs。
  2. **原生 `240×400` 上屏、隐藏下屏跳过与全帧清屏合并**：3DS 上屏原目标为 2× 垂直超采样 `480×400` 并经 `DisplayTransfer`（`flags 0x1001000`）缩放至 `240×400`。`renderer.cpp` 默认将 `480×400` 离屏 FBO 与深度模板缓冲按 X 轴半缩为原生 `240×400`（缩放 `glViewport` 与 `glScissor` 的 X/W），减半 BCM2763 片元着色与瓦片内存带宽；保留 `E:\oot3d\config.ini` 的 `aa_2x=1` 开关方便真机 A/B 对比。当左下屏浮层隐藏（`!gBottomVisible`）且 `240×320` 下屏已完成至少一整帧渲染后，在 `EndFrame()` 置位 `has_rendered`，此后跳过隐藏下屏绘制与 GPU 清屏（保持旧贴图不黑屏，切换显示后下一帧即完整重绘）。`FillTargetsPair` 对已由 GPU FBO 接管的地址免除每帧约 2.15 MB CPU `MemoryFill`，并把同目标的色/深清屏合并为单次 `glClear`。
  3. **修复每绘制 `BindFog`、`GlStateCache` 与按程序缓存 uniform**：`BindFog` 在线性雾 `mode == 1` 下按 `(mode, slope, offset)` 命中跳过重算，对同格式改用 `glTexSubImage2D`，并在 `p.fog_sampler < 0` 时完全跳过绑定。`renderer.cpp` 加入上下文 `GlStateCache`（在创建新目标、`Presenter::Draw` 后显式 `InvalidateGlState()`），按 `Program` 缓存原始寄存器并区分 `bone_generation`（`c20..c49`）与 `static_uniform_generation` 跳过未变常量/灯光/骨骼矩阵上传；`BindLights` 增加 `light_reg_generation` 短路，扩展几何复用静态向量。
  4. **减少场景切换编译与压缩纹理上传带宽**：`tev_shader_gen.{h,cpp}` 规范化 `PassThrough` TEV 阶段及未用纹理/边界位，并导出 `FragmentTexCoordMask()` 令 `GetProgram` 折叠片元未采样的 `TCj` 决策位。`texture.cpp` 使用 `kMorton` LUT 与单缓冲直接倒序解码；`kTexRgb565`、`kTexEtc1` 改传 `GL_RGB` / `GL_UNSIGNED_SHORT_5_6_5`，`kTexRgb5a1`、`kTexRgba4` 直传对应 16 位核心 GLES2 格式，`kTexI8`/`I4`/`A8`/`A4`/`IA8`/`IA4` 改传 `GL_LUMINANCE`/`GL_ALPHA`/`GL_LUMINANCE_ALPHA`；缓存改 `unordered_map` + 双路 32 位 `FastHash`，更新改用 `glTexSubImage2D`，并在总纹理显存超 12 MiB 时按 >180 帧未用淘汰并 `glDeleteTextures`。
  5. **RomFS 预读、传输、调度与 `-O2`/`-marm` 编译**：`srv_fs.cpp` 为 `gRomFs` 增加 64 KiB 对齐预读缓冲降低大场景切换文件服务 IPC 往返；`transfer.cpp` 缓存基址并用位扩展替代 `/31`、`/63`；`srv_hid.cpp` 采样周期从 `4273` µs 调为 `16667` µs（60 Hz）；`srv_gsp.cpp` `VBlankThread` 改用 `TTime` 绝对截止期节拍；`CMakeLists.txt` 对全部 `*.cpp` 启用 `-O2` 并对热路径启用 `-marm`（保留 `main_symbian.cpp` 与 `gles2_backend.cpp` 为 Thumb 以保持图形 SDK ABI）。

## D56 `0.4.17` HUD / CSV 性能诊断工具链与 EKA2L1 CPU 瓶颈定量定位（2026-12-13）

- Nokia 808 实测 `0.4.16` 较前版明显更流畅且流程完整，但仍报告帧率偏低（树屋内尚可，走出树屋门口到户外木平台跑动时明显变慢，同时真机 CPU 占用升至 90%+，成为明显瓶颈）。`0.4.17` 按用户要求加入由私有目录 `config.ini` 控制的屏幕帧率/耗时数字 HUD 与 1 Hz CSV 全指标采集，并先在 EKA2L1 完成树屋室内与户外门口平台的对照采样（[decisions](decisions.md)、[status](status.md)）。
- **私有目录 `config.ini` 覆盖优先级与双模式开关**：
  1. `runtime/src/config_parse.h` 提供纯 C++ `ParseIniInt()`（支持 `#`/`;` 注释、空白裁剪、无前缀误匹配），`runtime/src/loader.{h,cpp}` 的 `ReadConfig()` 按 `E:\oot3d\config.ini` < `E:<PrivatePath>config.ini`（即 `E:\Private\E56EBA06\config.ini`）< `C:<PrivatePath>config.ini` 顺序读取 `dump_shaders`、`aa_2x`、`show_fps`、`perf_log`（可在卸载不丢失 `E:\oot3d\` 存档前提下由私有目录单独开关诊断，或方便用户按需删除）。
  2. `show_fps=1|2` 在 `runtime/src/gpu/perf_hud.{h,cpp}`（`256×32` `GL_RGBA/GL_UNSIGNED_SHORT_4_4_4_4` 5×7 描边位图字库，居中置于 L/R 按键之间）绘制 HUD：模式 1 显示单行 `XX.X FPS  XXMS`；模式 2 显示双行（顶行 `FPS`/`MS`/`D`/`V`，底行 `CMD`/`DRW`/`TX`/`SWP`/`CPU`）。
  3. `perf_log=1` 以 1 Hz 窗口写出 53 列 `E:\oot3d\perf.csv`（涵盖帧率、命令列表、绘制/蒙皮/雾效/混合、程序切换与编译、纹理绑定/哈希/上传/显存、`GpuThread` 分阶段耗时、`svcs`/`tick_svcs`/`ipc_svcs`/`wait_svcs`、RomFS IO、DSP mix 及线程 CPU%）。两者均为 0 时走零开销快路径。
  4. `runtime/src/hle/kernel.{h,cpp}` 对主客体线程通过 `thread->host.Open(RThread().Id(), EOwnerProcess)` 采集 `RThread::GetCpuTime`（含已退出子线程累计）。EKA2L1 对跨线程 `GetCpuTime` 返回 `KErrNotSupported`（`guest_cpu_pct=-1`、HUD 显示 `CPU:--`），而 Nokia 808 真机实测可返回微秒级线程 CPU 时间（`check40` 已验证），故真机跑 `perf.csv` 可直接补齐三线程 CPU% 占比。
- **EKA2L1 定量定位结论（树屋内 `total_programs=59` vs 户外门口平台 `total_programs=74`）**：
  - 分离 EKA2L1 软件 GL 干扰：`sample` 显示 Mac iOS 模拟器 `Graphics thread` 有 **58.9%–64.1%** 时间耗在 `GLRendererFloat`（`gldRenderFillTriangles` 纯软件光栅化，`swap_us ~733–787 ms/s`）；这部分在 Nokia 808 上由 VideoCore IV 硬件承担，不构成真机主核瓶颈。
  - **真机单核 ARM11 CPU 的三大定量放大项**：
    1. **每帧全量纹理 CPU 哈希扫描（零上传场景占 `cmd_us` 过半）**：`runtime/src/gpu/texture.cpp:492-505` 每帧在 `tex_uploads == 0` 时仍对每个已绑定纹理整块执行 `FastHash`。树屋稳态（`perf_sim_treehouse.csv` 第 74–83 行 `14.35 FPS` / `perf_sim.csv` 第 320–368 行 `15.71 FPS`）每帧哈希 `21–24` 张纹理（`507–518 KB/f`、`7.67–8.12 MB/s`），`tex_us` 达 `3.87–5.25 ms/f`；到户外平台（`634–642` 行 `12.68 FPS` / `630–661` 行 `14.68 FPS` / `400–533` 行 `17.59 FPS`）增至每帧 **`45–47` 张（`580–795 KB/f`、`8.82–14.30 MB/s`）**，`tex_us` 达 **`5.75–7.17 ms/f`**（占 `GpuThread` `cmd_us` `11.18–13.29 ms/f` 的 **54%–56%**，在 1.3 GHz ARM11 上尤为沉重）。
    2. **无 VBO 缓存的客户端顶点指针提交与绘制倍率上升**：`runtime/src/gpu/renderer.cpp:1200` 每次绘制均直接传入客户端 RAM 指针调用 `glVertexAttribPointer`。走出树屋到平台后，每帧 `draws` 从 `33.0` 升至 **`75.1–129.0`（2.3×–3.9×）**，`verts` 从 `12.6K` 升至 **`30.6K–31.0K`（2.4×）**，`vbuf_bytes/f` 从 `123.5 KB` 暴增至 **`407–415 KB/f`（3.3×、`6.2–7.3 MB/s`）**，`prog_switches/f` 从 `22.0` 升至 **`44.9`（2.0×）**，`attr_us/f` 由 `0.40 ms` 升至 **`1.11–1.34 ms`（2.8×–3.3×）**；真机 GLES2 每帧需随每次 `glDraw*` 拷贝整批客户端顶点经 VCHI 送 GPU。
    3. **客体模拟与音频混音同挤单核**：`sample_treehouse.txt`（3,063 样本）与 `sample_kokiri.txt`（3,046 样本）对比显示，即便在帧率更低的户外采样区间（`12.68` vs `14.35 FPS`），`Symbian OS thread` 非等待活跃采样仍从 `538（17.6%）` 升至 **`827（27.2%）`**（**+53.7%** 绝对占比，按每帧换算 **+74%/帧**；其中 `guest_JIT+loop` `464 → 719`，锁竞争 `mutexwait` `466 → 880`），`dsp_cpu_pct` 从 `7.7%–9.4%` 升至 **`16.2%–18.3%`**（`~212 mixes/s`；注 `dsp_mix_us` 为含挂起的墙钟耗时，CPU 占用以 `dsp_cpu_pct` 为准）。同时出门切换过程（`369–398` 行）共读 RomFS `7.98 MB`（`24` 次、`svcs` 峰值 `3,197/s`）并编译 16 个新程序（`59 → 74`）。
- 结论：`0.4.18` 优先方向已明确（纹理脏页/采样/间隔哈希缓存、静态/动态 VBO 化消除客户端指针每绘制拷贝、精简热绘制提交开销），先由 Nokia 808 实采 `E:\oot3d\perf.csv` 获取真机 `guest_cpu_pct`、`swap_us` 与 `cmd_us` 实测值以敲定收益顺序。

## D57（2026-12-13）桌面硬件渲染对照与 GPU 输入读取

- 用本机源码编译的 Qt 桌面版测试。四秒 macOS sample 的 OpenGL 调用进入 AppleMetalOpenGLRenderer 和 AGXMetalG13X，GLRendererFloat 只出现在已加载映像清单。两版都在该实例运行，避免混用 D56 的 iOS 数据。
- `xcrun llvm-objdump -dr` 检查旧 texture.cpp.obj，BindTexture 内每 8 字节有两条 R_ARM_CALL memcpy（0x908、0x918）。树屋 522240 字节/帧对应 130560 次外部调用。用显式编译器内建复制固定长度，先判断指针对齐，仅对齐路径告知编译器 4 字节对齐。新目标文件的哈希循环无外部复制调用。ETC 块读取和 16 位索引扫描同样处理，不假定索引对齐。
- 维持原哈希值、每帧首次绑定全量读取和上传条件，不增加影子缓存。44 个旧版结果对照覆盖四种地址余数和尾字节。cmd_us 已包含 tex_us 和 attr_us，不能相加。桌面可比较提交开销，不能推算 808 的 CPU 占用或驱动等待。

## D58（2026-12-13）采样用的线程锁必须先于 GPU 创建

- 808 开启 show_fps=2、perf_log=1 后启动闪退。旧版任一条件成立时，GPU 都会在 gReady.Signal() 前执行 PerfInitOnGpuThread → GuestCpuTimeUs → Lock。主线程却在 WaitReady() 返回后才进入 StartMainThread → InitKernel 创建 gLock。因此首次采样必定使用未创建的 RMutex，早于创建 perf.csv。
- 本地 EKA2L1 1fc998a29 的 src/emu/kernel/src/svc.cpp 对无效句柄的 mutex_wait_ver2 返回 error_bad_handle，mutex_signal 直接返回。桌面跑通无法排除这个错误。未拿到手机 panic 记录，不能据此断定具体 panic 码。
- 0.4.19 把唯一一次 InitKernel 移到 gpu::Start 前，主客体线程也在同一把锁下注册。保留 CPU 统计、详细 HUD、CSV 和 D57 优化。

## D59（2026-12-13）808 低帧的第一轮真机数据优化

- 用户 CSV 中 uptime_ms 59130–64316 共 6 窗，93 帧 / 6248 ms，14.88 FPS。每帧约 76.66 draws、30629 顶点，编译、普通纹理上传、文件读取均为零。cmd_us 40.94 ms/f 已超过 33.33 ms，其中 tex_us 14.95、draw_us 9.54。swap_us 1.14，wait_us 22.73 是 GPU 线程等待队列工作，可能与客体、混音和 VBlank 重叠。混音 1.036 ms/块、DSP CPU 窗均 22%，不能把各线程耗时直接相加，不能把等待当作可删除的睡眠。
- 0.4.20 保留逐帧全量校验，ARM 对齐路径每次 32 B，预取范围限于输入，ROR 取代编译器产生的额外乘法，保留原摘要。仅在字变化时使程序、swizzle、雾和灯光缓存失效，照明表按行更新。整向量读连续 uniform 上传，保留部分向量、镜像写入和索引自增。
- 内联音频小块复制。仅单声道且左右历史相同时复用插值，滤波与混音仍逐声道进行。采样率、效果、显示分辨率和 60 Hz VBlank 不变。CSV 末尾追加 lut_us、hash_us 以区分纹理内部耗时，两者均计入 tex_us。下一步按手机同场景新 CSV 判断是否需进一步处理顶点提交、客体等待或哈希。

## D60（2026-12-13）顶点缓冲复用与分段测量等待

- 55 列手机日志按 0.4.20 归档。两版均筛选 total_programs=67、每帧 74–79 draws、无编译和普通纹理上传的窗口。0.4.19 的 D59 数字取 6 个连续窗口，本次为统一口径覆盖 8 窗，包含尾段慢帧。新日志取 17 窗。两者顶点数约 30.6–30.8K/f。命令处理从 42.22 降至 27.42 ms/f，纹理从 15.47 降至 6.57 ms/f（其中哈希 5.51，LUT 0.21），绘制调用从 9.77 到 9.85 ms/f。尚未达到 30 FPS。绘制调用耗时包含驱动与调度，不能仅凭日志判断都是数据拷贝。
- 0.4.21 尝试跨帧重用 GL_STATIC_DRAW 顶点缓冲。仅缓存对齐且步长覆盖全部使用字段的 1–128 KiB 流，末顶点按最后使用字段截断。每次绘制核对完整内容，跨帧相同才上传，变化时回到客户端数组。按地址与长度索引，快照与 VBO 各最多 2 MiB 有效数据，最多 256 项，8 帧不用回收。上限外、几何展开与索引仍走原路径。vertex_cache=0 可在同包作对照。SDK 的 memcmp 逐字节比较，改用按 16 字节比较和尾段处理。
- 旧 wait_us 是 GPU 线程等待队列信号的墙钟时间，含轮询超时和调度，不能直接从帧时间中扣除。CSV 追加 vbo_upload_bytes、vbo_reuse_bytes、pre_cmd_wait_us、post_transfer_wait_us。后两项是 wait_us 内互斥的子集，分别为本次呈现周期首个命令列表前的等待和显示传输后至下个列表或呈现前的等待，其余为中间等待。并非对 VBlank 的直接测量。保持原客体 60 Hz 时序。

## D61（2026-12-13）按内存刷新范围复用稳定顶点和纹理

- 同负载的 808 户外采样中，0.4.20 → 0.4.21 每帧 draw_us 从 9.85 降为 5.06 ms，但 attr_us 从 2.08 升至 6.93 ms。两项合计 11.92 → 12.00 ms。每帧复用 251467 B 顶点，仍需比对内容，另有纹理哈希 5.39 ms。先减少重复扫描。wait_us 23.53 ms 中首列表前 3.98、显示传输后 0.05，余下约 19.51 ms。队列等待可能与客体工作重叠，保留原时序。
- 0.4.22 在 GPU 线程用 64 KiB 表记 4 KiB 页版本。GSP 刷新和失效通知通过队列锁下的 64 项暂存区交给 GPU，溢出全失效。DMA、填充、传输和纹理复制也标记写入。稳定且连续使用的项在页版本未变时复用，每 8 帧重新核对。页冲突会多做检查。未通知的直接写入可能导致最多 7 帧额外延迟。
- cache_mode=1 默认开启，0 恢复原校验频率，2 对预计可跳过的检查仍校验并记录差异。vertex_cache 独立保留。CSV 末列 vbo_check_bytes 记录参与比对的字节数。

## D62（2026-12-13）区分采样开销与列表等待，分块处理单声道

- 0.4.22 手机户外按 D60 口径每帧仍有 5 个命令列表，GPU 线程队列等待 26.38 ms，其中首列表前 7.56，显示传输后 0.03，其余 18.79。命令执行 20.97 ms，负载下降后仍可能跨过 60 Hz 时序的呈现机会。先区分等待位置，不改 VBlank 或提前报告完成。
- 77.798 秒结束的窗口 1028 ms 仅 4 帧，cmd、other_gsp、present、swap、wait 和 poll 合计 271 ms。其余 757 ms 未定位。原采样在 GPU 线程每秒同步 Flush，属于未计时部分之一。0.4.23 仍每秒 Write，退出时 Flush，异常断电可能丢尾部。CSV 第 61 列 csv_write_us 统计本窗口起点写上一行的格式化和写调用。62–66 列按本呈现周期已完成 1、2、3、4、≥5 个列表分摊其余等待，和 pre_cmd、post_transfer 两项之和应等于 wait_us。它们包含线程调度，不能直接换算成可节省的时间。
- 户外稳态匹配窗（单列上述异常窗）DSP 线程 CPU 窗均约 20%。0.4.23 对左右历史一致、速率不超过 2 倍且本块不跨缓冲边界的单声道按块解码，ADPCM 按 14 样本复用系数。后声道增益为零时只累加前声道。保留原插值、滤波、队列、音量及采样率。

## D63（2026-12-13）按场景负载匹配，统计呈现间隔

- 0.4.23 户外累计程序只有 65–66 个，沿用 67 会把所有样本排除。两版统一筛选程序 ≥65、74–79 draws/f、30.5–31.1K 顶点/f、无编译或普通纹理上传。室内再限 12–13.5K 顶点/f，排除出门时含 7 次读取、仅 11K 顶点的 1.9 秒过渡窗。保留负载匹配的慢窗。0.4.22 户外样本构成略变，数值与 D62 略有差异。
- 手机户外 1475 列表 / 295 帧。28.05 ms/f 队列等待中首列表前 7.93，第 1–4 个之后合计 1.18，第 5 个及以后 18.89，显示传输后 0.05。室内末段也有 18.72 ms。这个分段无法确定客体在等什么。CSV 写入 0.031 ms/f，不能追溯上次停顿成因。
- 0.4.24 维持原 60 Hz 模拟 VBlank 和中断语义。CSV 新增 vb_gap1/2/3/4plus，按 GPU 线程每次取出的最新呈现请求所带的 GSP VBlank 序号差计数，首帧无前值。merged_presents 计尚未取出即被覆盖的请求，present_queue_us 计最新请求入队至取出的累计墙钟时间，可能与其他阶段重叠。均不测量物理面板。
- 连续无副作用寄存器写入和整掩码 shader code/swizzle 上传走批处理。保留 VS/GS 镜像、独立游标、回绕与变更计数。浮点向量按解码后位模式判断变化，重复写入仍推进游标，减少不必要的 GL uniform 更新。

## D64（2026-12-13）确认三周期占比，测量第五个列表完成时刻

- 按 D63 筛选的 0.4.24 手机平台窗口，343 帧中 32 次间隔 2 个模拟 VBlank，269 次间隔 3 个，42 次至少 4 个。队列合并为零，呈现排队总计 4 ms。室内 230 帧有 184 次间隔 2 个。确认请求节奏不同，原因仍可能包括客体准备、GPU 命令执行、线程调度或客体同步。保留原始 60 Hz VBlank。不要直接扣除列表后的等待或提前触发完成中断。
- 0.4.25 用上一呈现请求入队时刻作起点，测 GPU 线程第五个命令列表完成回调返回时的墙钟偏移。仅取恰好五个列表、当前请求无合并且完成时刻在两次请求之间的样本。CSV 末尾依次追加 index_reuse（复用最大值的索引元素数）、list5_samples、list5_elapsed_us（累计）、list5_by_33ms（≤33334 µs）、list5_gap3_by_33ms（其中呈现间隔为 3）。这个阈值代表两个名义周期，不能给出物理 GPU 完成时间，也不能证明客体当时已准备好交换画面。
- 顶点属性处理在手机户外占 3.84 ms/f。对 4 字节对齐的 128–65536 个索引按地址、数量、元素宽度查快照。每次完整比较，命中复用最大值。内容变动立即重算，避免沿用错误范围。上限 256 项、512 KiB 有效数据，超过 8 帧不用回收。几何展开和未命中预算走原扫描。index_cache=0 可单独关闭。

## D65（2026-12-13）按模拟刷新事件检查三周期帧的提交与完成顺序

- 0.4.25 手机户外 163 帧中，97 帧在上一次呈现入队起 33.334 ms 内返回第五次列表完成回调，仍有 85 帧间隔 3 个周期。三周期帧共 136，85/136 = 62.5%。树屋 113 帧均在阈值内，20 帧仍相隔 3 个周期。VBlank 线程按绝对截止期计时，入队可能晚于截止期，两个实际事件之间的墙钟间隔可小于 33.334 ms。完成回调返回也不代表显示传输或客体帧缓冲切换已就绪。
- 0.4.26 将模拟 GPU 线程从 EPriorityMore 调为 EPriorityNormal，测试优先运行负责 GSP 中断的高优先级客体线程是否减少响应延迟。VBlank、HID、DSP 和客体线程优先级保持原值。保留 60 Hz 节拍。gpu_priority=1 恢复旧优先级。索引缓存虽复用约 14139 个索引/f，手机属性处理 3.84 → 4.03 ms/f，暂时默认关闭；index_cache=1 可恢复。两项变更同时使用时不能由单次比较分离各自贡献。
- 在 HLE 内核锁下记录事件的下一次 VBlank 序号。若上一呈现序号为 N，事件序号为 N+1 或 N+2，说明发生在第二次刷新处理前。CSV 78–82 列仅统计未合并、间隔 3、期间恰好提交并完成各 5 个列表的样本。gap3_order 是样本数，gap3_submit2 和 gap3_done2 是最后一次提交与完成分别早于第二次刷新的数量，gap3_transfer 是含显示传输完成的样本数，gap3_transfer2 是最后一次显示传输完成早于第二次刷新的数量。事件按期间计数，未关联具体帧缓冲地址。P3D/PPF 是模拟中断，不代表实体 GPU 的完成栅栏。

## D66（2026-12-13）保留普通优先级，分段检查末次提交

- 0.4.26 手机树屋 30.06、户外 26.27 FPS。主样本 84 个三周期帧全部有五次列表提交和完成。只有 10 次在第二次刷新处理前提交完，0 次完成全部列表。入队后平均等待呈现 0.63 ms，无请求合并。Swap 墙钟从 1.31 升至 10.49 ms，同时首列表前等待从 6.46 降至 0.07 ms，可能有客体工作和调度重叠。不能把整个 Swap 时间算成可节省时间。两项配置同时变化，无法分离优先级和索引缓存的贡献。保留 gpu_priority=0、index_cache=0 与 60 Hz 节拍。
- 0.4.27 使用 ARMv6 USUB8/USUB16 与 SEL 并行求对齐索引的最大值，非对齐数据和尾部逐项处理。普通绘制按顶点流有效范围做一次地址映射，几何展开仍按字段。避免每次设置属性后立即解绑 VBO，在切回客户端数组、几何展开、呈现和删除当前缓冲时解绑。
- 每个列表入队时在同一环形队列槽保存时间，出队时复制。新增 CSV 83–90 列按 gap3 和 other 分两组，分别记录样本数及从前次呈现入队到第 5 列表入队、再到执行起点、再到完成回调返回的累计微秒。沿用 D64 合格条件并排除时间倒序，other 包含所有非三周期间隔。首段含此前绘制和客体工作，不等于纯客体 CPU 耗时。该统计不推断第 5 列表就是主要绘制列表。

## D67（2026-12-13）比较末次提交前的工作与等待

- 0.4.27 手机户外按 D63 筛选 500 帧，85 个三周期帧中 77 个到第二次刷新处理时尚未提交完 5 个列表。470 帧有完整时间戳。83 个三周期样本的末次提交、排队、执行分别为 38.30、0.69、0.17 ms，387 个其他样本为 28.30、0.46、0.09 ms。三周期与其他样本在提交前已相差约 10 ms，无法从该段直接区分线程调度、此前绘制和客体准备。保留 60 Hz 和 0.4.26 的线程优先级。
- 0.4.28 复用前四个列表的起止时间戳。CSV 91–97、98–104 分别统计三周期和其余周期的有效数、上一次呈现请求到首列表开始、列表 1–4 各自执行到完成回调返回、剩余间隙。每项裁剪到第五次提交，时间倒序和跨前一请求的样本跳过。分项之和仅在样本一致时与 D66 的 submit_us 比较。首段可包含 Swap、已有调度与排队，间隙也不等于客体 CPU 时间。
- 线程表只追加且登记时持有引用，遍历已登记范围。事件重复置位时无新的就绪转换。按变化对象筛选等待者，wait-all 仍复检所有对象，唤醒后仍由原逻辑检查并获取。地址仲裁直接通知按原优先级选中的线程，保留通知标志、防重复和超时排空。SVC 与 GSP 现场保留，定长拷贝改用编译器内联。

## D68（2026-12-13）分开测量第二列表的墙钟和渲染线程 CPU 时间

- 0.4.28 手机户外，329 个有效样本中三周期 77 帧、其他 252 帧。到末次提交分别 36.94 和 29.05 ms，其中第二列表 21.53 和 15.24 ms，解释约 80% 的均值差。此处仅算提交前重叠部分，包含调度和驱动等待。不能据此断定 GPU 饱和。树屋的差异主要出现在首列表前。
- 0.4.29 详细模式用 RThread::GetCpuTime 测量第二列表含完成回调的线程 CPU 时间。CSV 105–107、108–110 分别是三周期及其余周期配对样本数、完整第二列表墙钟和线程 CPU 累计微秒。分别除以本组配对样本数，零样本表示不可用。受计时精度和调用边界影响，两者之差只能估计非运行时间，不能进一步区分抢占与阻塞。
- 手机户外 uniform 设置平均 2.90 ms/f。按 VS 常量行记录变化版本，每个链接程序保留打包结果和对应版本（约 1.9 KiB/程序）。初次完整上传，此后只重打包有变化的映射行，无映射变化时跳过 c 数组上传。保留骨骼与其他参数的独立更新。收益待真机验证。

## D69（2026-12-13）区分户外前后两段，复用程序键哈希

- 0.4.29 按 D63 户外 414 帧，三周期 150 帧对比其余有效 245 帧，第二列表墙钟 20.66 vs 15.09 ms，线程 CPU 12.98 vs 9.71 ms。前四个匹配窗口（累计 66 个程序）82 帧只有一帧不属于三周期。后 12 个匹配窗口（67 个程序）332 帧中可配对 69 和 244 帧，墙钟 21.03 vs 15.02 ms，CPU 13.61 vs 9.67 ms。相差约 3.94 ms CPU，另约 2.08 ms 可能来自等待或调度。程序总数只是本次运行的阶段标记，不能断言增加一个程序使帧率回升。
- 0.4.30 保留 FNV 和现有程序表，用绘制序号预测 128 个槽之一，逐字比较原哈希输入（代码和 swizzle 的摘要或几何路径标识、VS 参数、完整片元键），只复用计算到片元键为止的哈希。顶点路径和蒙皮条件照常处理。新增 CSV 111 列 program_hash_hits 为复用次数。112–117、118–123 列对 D68 两组有效样本累加第二列表的程序、常量、纹理、固定状态、属性、绘制墙钟微秒。分母沿用各组 l2_cpu_n，不重复计入纹理内的 LUT 和 hash，剩余时间包含命令解析及回调。各项包含抢占，不能视为分项 CPU。

## D70（2026-12-13）错开稳定纹理和顶点缓冲的周期校验

- 0.4.30 户外 95 个三周期样本与其他 399 个有效样本相比，第二列表墙钟多 6.82 ms，其中属性 +3.02、纹理 +2.25、常量 +0.61、绘制 +0.47、程序 +0.18、固定状态 +0.02 ms。属性与纹理占差值约 77%。两个缓存原来都在稳定后每 8 帧复查，因此同帧稳定的资源可能持续在同一帧复查。原日志只有窗口总字节数，尚不能证实慢帧是复查引起的。
- 0.4.31 在资源首次稳定时，按本帧已分配字节数选未来 1–8 帧中负载最小的帧，平手选最晚。之后保持 8 帧周期。共用 GPU 线程帧号，两类资源同时分配。页版本改变、使用中断、内容变化仍按原规则重新验证。D61 所述未通知写入风险仍在，最长复查间隔不增加。CSV 124–127 列为 D68 两组第二列表的纹理哈希和 VBO 校验累计字节，除以各组 l2_cpu_n。128 列为窗口内单帧全部列表这两项之和的峰值，含在首次检查时计入的完整长度，并非总线实测流量。

## D71（2026-12-13）强制校验后保留周期复查的帧位置

- 0.4.31 户外第二列表中，101 个有效三周期样本平均校验纹理 263315 B、VBO 194488 B，454 个其他样本为 1769 B、9837 B。合计相差约 39 倍。墙钟 22.18 vs 15.54 ms，渲染线程 CPU 14.24 vs 9.54 ms。校验集中在慢帧，尚不能从这组数据判定校验触发原因或可节省的全部时间。
- D70 的首次分散在页面失效或不连续使用时会被覆盖。同一帧重新确认未变的资源都会在 8 帧后到期。0.4.32 为每个稳定项保留原定帧号模 8 的余数，强制校验后按该余数恢复下一次复查，间隔 1–8 帧。内容改变后重新分配。页变更和使用中断仍强制校验，不增加未通知写入的最大延迟。
- CSV 129–132 列按 D68 的两组样本分别统计第二列表页版本变化、周期到期触发的校验字节，页变化优先。页变化含页别名和全失效，不表示资源必然改写。两项以外包括未稳定、使用中断和审计模式主动核对，和不应大于对应组 124–127 列的纹理与 VBO 校验总量。

## D72（2026-12-13）区分呈现和绘制的连续性

- 0.4.32 户外第二列表三周期 111 帧，平均校验 224822 B，其中周期到期 56231 B、页版本变化 0 B。其他有效样本 513 帧，平均 86865 B，周期到期 75900 B、页版本变化 0 B。两组剩余量约 168591 vs 10964 B。剩余量含使用中断、未稳定等因素，不能直接认定原因。部分窗口的列表总数恰好是帧数的五倍，却有多次呈现未满足五列表计时条件。队列先排空再处理呈现，绘制和呈现可能跨界。
- 0.4.33 用有 PICA 程序查找的呈现序号判断资源是否连续使用，跳过没有绘制的呈现。周期复查、淘汰、页变更校验仍按原规则，未通知的直接改写在空呈现后可能比上版晚发现，仍受原 8 帧上限约束。未改变 VBlank 或呈现顺序。CSV 133–136 列为无程序查找的呈现次数、使用中断引起的全帧累计校验字节，以及 D68 两组的第二列表对应字节。页变化优先于使用中断，后者优先于周期。空呈现不等于屏幕没有更新。

## D73（2026-12-13）在 GSP 队列中保留呈现请求的位置

- 0.4.33 手机户外 460 次呈现中 20 次没有绘制，416 次满足五列表计时条件。第二列表三周期与其他有效样本平均校验 90606 和 88782 B，差异已经很小。平均等待取出呈现请求 1.50 ms，上一版 2.03 ms。树屋也有 7 次空呈现且能维持 30 FPS，因此空呈现不能单独解释掉帧。
- 原 GPU 线程先取最多 32 个命令，遇队空才处理呈现，后到命令可能越过呈现。0.4.34 在同一队列锁下记录请求时尚未出队的命令数，执行到该位置先呈现，再继续处理后到命令。当前执行中的命令由同一个线程完成。合并请求仍取最新屏幕和最新边界，保留批次上限、60 Hz VBlank 和 GSP 完成中断。取呈现时若仍有待执行命令且尚未安排唤醒，补发工作信号。代价是后到命令可能需要等 Swap 返回。
- CSV 137–138 列统计取出呈现时仍有后到命令的次数及这些命令的总数。与空呈现、五列表匹配数、呈现排队、三周期比例和 FPS 一起观察。计数不代表节省的帧数。

## D74（2026-12-13）单列精灵相关高绘制量区间，减少顶点常量传输

- 0.4.34 手机匹配户外窗口中 18 次呈现将 54 条后到命令留到呈现后，空呈现从 20 次降至 0，406 帧均有完整五列表计时。三周期帧占比反而从 27.2% 升到 39.9%。保留队列顺序保证，不能把消除空呈现等同于加速。
- 用户反馈在户外唤出精灵时降至 20 FPS。D63 的 74–79 次绘制筛选排除了这一候选区间。额外分析累计程序数 ≥65、80–86 draws/f、30500–31300 顶点/f、无编译或普通纹理上传的窗口。仅作为高绘制量对照，0.4.34 没有动作时间戳。该次较早的普通负载窗口也有 20 FPS。
- 0.4.35 每次只从 c 数组起点传到末个修改的行，首次全部上传，后缀保留在各链接程序内。骨骼数组不变。CSV 139–142 列为 c 数组实际上传和省下的 vec4 行数、按下按键或指针时游戏按键位的并集、落在下屏的按下次数。后两项仅在详细模式采集，不记录坐标，不推断游戏状态。

## D75（2026-12-13）按输入与负载分段，对照逐绘制计时开销

- 0.4.35 手机 perf (16) 中户外按下事件只有 A（pad_mask=1），没有 L。83.779、95.979、101.029 s 为对应窗口结束时刻，并非按下时间。完整高绘制量窗口在两段分别为 25.10、27.91 FPS。67.448–76.649 s 已有 184 帧连续三周期，先于上述按键，负载 75.5 draws/f。仅凭精灵出现无法解释全部低帧。此段第二列表线程 CPU 约 12.65 ms，之后六个窗口为 10.52 ms，常量传输行数相近。
- 约 76 次绘制每次调用 8 次 UniversalTime，另有纹理哈希计时。为量化这部分干扰，0.4.36 在 perf_log=1 下按 CSV 窗口重复开、关、关、开，抵消部分时间趋势。perf_log=2 固定全量，关闭 CSV 时保留原 HUD 行为。命令列表、编译、呈现、线程 CPU 和数量统计仍持续采集。第 143 列 draw_timing=0 时 29、31–35、54–55、112–123 列未测量，值零不能纳入分项均值。HUD 涵盖未测帧时 DRW、TX 显示 --。不要把两组整体 FPS 当成发布包性能，按负载分组并检查相邻窗口。

## D76（2026-12-13）稳定索引缓冲与固定计算耗时对照

- 0.4.36 手机 73.444–107.247 s 内 676 帧全部三周期，其中 675 帧的第 5 列表未赶在第二次刷新处理前提交。两种采样模式均持续掉帧，户外 A 首次出现在 82.647 s 结束的窗口。此前 60.196–73.444 s 345 帧平均命令 19.17 ms，低帧段 24.17 ms。渲染与客体线程按窗口 CPU 百分比估算每帧分别从 13.46、8.56 升到 16.22、10.00 ms。帧时与负载共同变化，不能据此确认 CPU 降频或 GPU 饱和。
- 0.4.37 index_cache=2 默认对已有的索引快照逐次全量比对，跨帧相同且启用的顶点数组全部来自 VBO 时才上传静态 EBO。每次绘制后解绑。内容变化或回收时删除，保留原快照 512 KiB 和 256 项上限，额外 GL 数据最多 512 KiB，不含驱动管理开销。0 恢复 0.4.36 逐次扫描，1 仅缓存快照和最大下标。对齐、数量限制和几何展开路径不变。
- 保留 D75 对照。CSV 144–145 列为首次上传、随后复用的 EBO 字节数。146 列为每个 CSV 窗口结束时在渲染线程执行固定 32768 次相关整数运算的线程 CPU 微秒，计时不可用或分辨率不足为 -1。仅在写日志时执行，探针开销计入下一窗口，不计入命令时间。只可作同设备同版本相对比较，不能由此直接推算 MHz 或温度。

## D77（2026-12-13）按程序比较恢复原值的常量

- 0.4.37 手机户外前两段（时间见 status）探针中位数 244 → 183 µs，第二列表线程 CPU 12.24 → 10.38 ms，墙钟 20.31 → 16.45 ms。支持有效计算速度发生变化，无法判定时钟频率、温度或原因。A 键窗口起前三秒到随后六秒探针中位数均为 183 µs，第二列表 CPU 10.69 → 10.91 ms，墙钟 16.44 → 17.26 ms，不能以降频解释全部慢帧。EBO 复用量相同，跨版本平均 FPS 受运行阶段影响。
- 逐绘制计时开启时普通和高绘制量户外常量设置各约 3.5 ms/f。0.4.38 版本号变化时，再与各程序上次打包的 vec4 做位比较。寄存器经过中间值又恢复时，仍更新版本，缩短上传前缀或省去整次上传。第一次全部上传，保留有符号零和 NaN 位模式。CSV 第 147 列 restored_rows 只统计相对 D74 额外省下的行数，包含于 saved_rows 中。收益需对照实际命令时间。

## D78（2026-12-13）0.4.39 同包比较常量上传与第二列表长停顿

- 0.4.38 手机少传约 11% 普通户外常量，逐绘制计时开启时 uniform_us 从 3.48 升到 4.38 ms/f。按每窗固定计算耗时 ≤190 µs 分组，.37 和 .38 普通户外快组占 635/716 和 211/402 帧，分别 28.28 和 25.49 FPS，慢组 19.99 和 20.66 FPS。构成差异大，且固定计算只在窗末运行一次，不能按它推断整窗时钟。
- 树屋 53.445 s 窗 7 帧，第二列表 6 个有效样本累计墙钟 369375 µs、CPU 36652 µs。63.777 s 窗 8 帧，8 个样本累计 464375 和 42419 µs。无编译、普通纹理上传或文件读。不能将墙钟差归因于比较指令，亦不能区分驱动阻塞和调度抢占。
- 0.4.39 非对照模式默认使用 .37 按版本上传。perf_log=1 时按每八个 CSV 窗交替比较开关 01101001，和原逐绘制计时 10011001 正交，每种组合两次。相同的程序缓存始终保存最新内容，切换时不清缓存。第 148 列 compare_rows=1 使用 .38 逐位比较。149–151 列 long_l2_n、long_l2_wall_us、long_l2_cpu_us 从原配对样本中单列墙钟 ≥33334 µs 的第二列表，累计次数与两类时间，仍包含在原统计内。未配对样本不计入。无需改配置。

## D79（2026-12-13）保留按版本上传，测量重复顶点属性设置

- 0.4.39 手机普通户外比较关/开为 24.84/24.87 FPS，逐绘制计时开启的常量设置 4.312/4.359 ms/f。第二列表全组线程 CPU 10.86/11.07 ms。高绘制量仅各 5 窗，固定探针 >190 µs 的窗口各覆盖 21/116 和 91/119 帧。比较减少传输量但未显示稳定净收益，0.4.40 固定用 .37 版本检查和前缀上传。删除逐行比较实现、配套测试和两列专用统计。长停顿三列移至 147–149。
- 两段连续 20 FPS 均无第二列表 ≥33.334 ms 的配对样本，也没有编译或纹理上传。186 次三周期中 185 次在第二次刷新处理时尚未提交完 5 个列表，故优先减少正常绘制路径开销。普通户外 attr_us 约 2.88–3.17 ms/f，含属性解析和校验，并非全是驱动时间。
- 0.4.40 按顶点属性位置缓存数组的缓冲对象、地址或偏移、类型、大小和步长（归一化固定关闭），固定值按位比较。数组与固定值切换、几何展开、VBO 删除、呈现后状态失效时重新设置。保留原数据校验与绘制。perf_log=1 沿用 D78 的 01101001 对照窗口改为开关该缓存，其他模式启用。150–152 列 cache_attribs、attrib_requests、attrib_saved 分别表示开关、普通绘制中请求的指针和固定值设置次数、其中省去的调用次数。
- 清理已结束的试验分支。移除单独缓存索引最大值的模式，保留静态 EBO 所依赖的快照和最大值校验。index_cache=2 为默认，其他值走扫描。移除 gpu_priority 提权对照，保持普通优先级。D65–66 的两项改动同时发生，旧开关仅用于重现历史配置，不能推断各自的独立效果。历史 CSV 仍按原表头读取。

## D80（2026-12-13）只传首末变更行之间的顶点常量

- 0.4.40 手机普通户外按窗末 probe_cpu_us >190 和 ≤190 分为 319、433 帧。慢探针组三周期与其他有效样本在第五列表提交前，首列表前分别 14.45/10.31 ms，第二列表重叠时间 20.79/15.78 ms。快探针组为 13.41/10.76 和 18.44/15.69 ms。两个阶段都有贡献。首段包含呈现与调度，不改变 VBlank、线程优先级或设备电源设置。
- 0.4.41 固定启用属性缓存，移除其对照开关与计数。沿用逐行版本判断，首传完整，之后对 c 或 cs 一次上传从最早变更行到最晚变更行的连续区间，不比较浮点内容。按程序和首次用到的起点查询并缓存位置，找不到则从零开始。不假定 GLSL 数组位置连续。cb、cn 不变。perf_log=1 时沿用 D78 顺序，150–152 列改为 trim_uniforms、prefix_rows（实际额外跳过的开头行数，属于 saved_rows）、range_queries（首次位置查询次数），须核对表头。其他模式启用。

## D81（2026-12-13）拆分提交、渲染线程排队和 GSP 通知

- 0.4.41 手机普通户外 566 个三周期与 761 个其他样本到第五次提交平均 35.850/29.310 ms。首列表开始前 13.815/10.867，第二列表 19.464/16.257，两项合计解释 6.155/6.540 ms。第二列表线程 CPU 11.724/10.353 ms，墙钟差中约 1.84 ms 不能由该线程执行时间解释。第五列表本身排队 0.791/0.660、执行 0.119/0.091 ms，未显示主要差异。
- 0.4.42 保持现有优先级和 60 Hz，固定使用范围上传（位置不可用仍从零上传）。CSV 150–151 为 prefix_rows、range_queries。152–154 为 GSP relay 事件直接通知阻塞线程的有效次数、发信号前至信号量返回后、再到重新取得内核锁的累计微秒。含 VBlank 等通知，按重新加锁所在窗口计，不含已唤醒、立即可取、超时、间接等待者。不是调度器硬件计数。
- 155–160 和 161–166 为 gap3 和 other 两组有效数、前次呈现请求到首列表入队、入队到执行、入队早于前次 Swap 返回的次数、排队中与前次呈现截至 Swap 返回重叠的时间、第二列表完成回调墙钟。按各组 first_n 作分母。排除时间倒序与前次请求前已提交的首列表。前两段和为首列表开始前时间，重叠含合成，回调含锁和调度，不重复相加。采样本身增加时间读取。

## D82（2026-12-13）808 前台拨号与挂机键

- 使用 Symbian EStdKeyYes/No（0xC4/0xC5）。拨号键单次按下切换下屏，失焦或显示变化时清除按下状态。挂机按下走窗口关闭路径，不代替游戏内存档。没有全局截键。EKA2L1 control 的 call/end 是 Application0/1（0xB4/B5），验证用数值扫描码。

## D83（2026-12-13）0.4.42 真机时序与按键反馈

- 普通户外三周期 75 帧与其他 697 帧分别到首列表提交 0.267/0.251 ms，排队 12.482/10.851 ms，其中与上次呈现至 Swap 返回重叠 11.460/10.204 ms。全部首列表在前次 Swap 返回前已提交。第二列表墙钟 17.015/15.811 ms，线程 CPU 10.295/10.096 ms。第五列表提交时刻 32.773/28.882 ms。GSP 7054 次直接唤醒恢复与重新加锁平均 8.08/9.64 µs。没有平均唤醒延迟主导的证据，未覆盖所有客体等待。下一步优先分开测上一呈现请求取出、合成及 Swap 与首列表的重叠。尚不能断定驱动内部等待原因或直接扣除 Swap。
- 93.353 s 前普通户外匹配 620 帧 28.92 FPS，第二列表无长样本。随后匹配 152 帧 24.80 FPS，5 个长样本平均墙钟 48.95 ms、CPU 11.29 ms。无焦点时间戳，不能归因于挂机键。高绘制量三周期与其他首列表排队 12.386/10.935 ms，第二列表墙钟 16.562/16.322 ms。跨轮结果不单独归因于代码。
- 用户确认 808 拨号键切屏生效，挂机退后台可接受，不再修改按键。桌面验证的退出不等于手机退出。

## D84（2026-12-13）挂机键完全交给系统

用户要求移除挂机键处理，取代 D82 的挂机逻辑。应用不再把 EStdKeyNo 转换为关闭事件，不注册全局捕获。保留 EStdKeyYes 切屏，以及系统实际发出关闭请求时的退出流程。退后台不代表进程退出或日志已刷盘。

## D85（2026-12-13）0.4.43 呈现/长停顿/三周期与间接等待诊断

- 为一次真机采样同时回答 D83 后交接文档的 1–3 项排查优先级，在保持渲染、调度、60 Hz 节拍和 D84 按键逻辑不变的前提下，于 `0.4.43` 在原 166 列之后追加 87 列诊断指标（总计 253 列，仅在 `PerfDetailed()` 时采样）。
- **呈现与 Swap 同帧拆解（167–194 列）**：`Presenter::Draw` 在帧循环内（不含启动首画）细分上屏、下屏、触控叠加层与 HUD 耗时（167–170 列）；`Swap()` 起止记录单帧与 `gap3`/`other` 分组线程 CPU 耗时及样本数（171–172、182–183、193–194 列）。`ListTiming::First` 将同帧 `[request, list1_start]` 无重叠、无遗漏切分为 `take`（取请求前等待）、`pres_draw`、`pres_swap`、`post_house`、`post_poll`（`PollInput` 窗口）与 `post_wait`（6 段之和等于 `prepare + queued`），并用 `OverlapUs` 拆出与首列表排队 `[list1_submit, list1_start]` 重叠的 `ov_take`、`ov_draw`、`ov_swap`（3 段之和等于 `swap_overlap`）。
- **单列长停顿与焦点追踪（195–214 列）**：`PollInput` 记录 `kFocusLost`/`kFocusGained` 次数、末次 `uptime_ms` 时间戳、`kDisplayChanged` 次数及跨窗保留的 `unfocused` 状态；`vbo_check_us`（201 列，属 `attr_us`）在 `PerfDrawTiming()` 时测量 `BindStaticStream` 快照比对与 `IndexLimit`/`MaxIndex` 扫描。`List2Tracker` 在第二列表执行期追踪每个绘制阶段与 `parse_gap`（10）、`callback`（9），当 `wall >= 33334` µs 时单独累计 `long_l2` 各阶段耗时、校验字节及最慢单阶段峰值（`max_stage_us`/`max_stage_id`：1 prog、2 uniform、3 tex_other、4 state、5 attr_gl、6 draw、7 tex_hash、8 vbo_check、9 callback、10 parse_gap）；`draw_timing=0` 时仅记录非逐绘制字段。
- **三周期三分桶与间接等待长尾（215–253 列）**：将合格 `gap3` 帧按第二次刷新处理前状态拆为 `g3_late`（未提交完第 5 列表）、`g3_pend`（已提交未完成）和 `g3_done`（已完成），分别累计 `n`、`tr2` 与 `first`/`swap`/`l2`/`l5_sub`/`l5_done`。`kernel` 扩展 `WaitTimingAll`，把全部唤醒按 `relay`（1）、非 relay 的 `WaitSynchronization`（2）和 `ArbitrateAddress`（3）记录总次数、总耗时、单次 `dispatch + relock >= 1000` µs 慢唤醒及 `max_dispatch`/`max_relock`。

## D86（2026-12-13）0.4.43 真机 253 列诊断结果与下一阶段方向

- **归档与整体口径**：`Downloads/perf (7).csv`（93 窗 253 列，SHA-256 `2faaae8315ca1acdef8dc6116ddbfb6c1825aaa6a59797b1a93926b0e9a0a95f`）`cmp` 归档 `$PHONE/full0443/phone.csv`，`check.py` 通过。树屋 3 窗 91 帧 30.01 FPS（`dt0` 30.69 / `dt1` 29.67）；普通户外 27 窗 731 帧 26.68 FPS（`cmd` 19.23 ms、`gap3` 22.2%），其中聚焦 26 窗 709 帧 26.88 FPS（`dt0` 13 窗 366 帧 27.76 FPS / `cmd` 18.68 ms，`dt1` 13 窗 343 帧 25.99 FPS / `cmd` 19.43 ms），失焦末窗 1 窗 22 帧 21.61 FPS；高绘制量 9 窗 217 帧 23.60 FPS（`dt0` 24.29 / `dt1` 22.75 FPS）。26 个聚焦普通户外窗中有 25 窗 `probe_cpu_us <= 190`（中位数 183 µs，仅 1 窗 275 µs）。`0.4.43` 在 `dt1` 新增逐绘制 `PerfNowUs` 使聚焦普通户外 `gpu_cpu` 增加 `0.58 ms/f`（`13.35 -> 13.93 ms/f`，约 `-1.77 FPS`），后续版本须清理已完成诊断使命的重埋点。
- **优先级 1（呈现与 Swap 拆分）**：真机 `GetCpuTime` 有效，证实 `Swap()` 绝大部分为非 CPU 等待/抢占：树屋 `swap=6.50 ms` / `swap_cpu=0.425 ms`（`n=91`）；聚焦普通户外 `present=0.34 ms`（`top=0.01, bot=0, pad=0.05, hud=0.27`）、`swap=10.48 ms` / `swap_cpu=0.483 ms`（占墙钟 <5%）；高绘制量 `present=1.44 ms`（`top=0.06, bot=0, pad=0.64, hud=0.71`）、`swap=9.98 ms` / `swap_cpu=0.457 ms`。聚焦普通户外 `gap3`（`156`）vs `other`（`553`）首列表前六段切分为 `take=0.31/0.27`、`p_draw=0.62/0.25`、`p_swap=11.09/10.30`（CPU `0.47/0.49`）、`house=0.74/0.62`、`poll=0.33/0.26`、`wait=0.05/0.02 ms`，重叠 `11.30/10.52 ms` 中 `ov_swap` 为 `10.78/10.16 ms`（95%–97%）。`swap_us` 随 `guest_cpu` 同向增长（树屋 6.50 vs 6.00 ms，户外 10.48 vs 8.57 ms），反映 `GpuThread`（`EPriorityNormal`）在 `Swap()` 中短暂阻塞时让出 CPU 给同优先级客体线程运行并完成首列表提交。高绘制量 `touch_events=0`、`pad_mask=0`，但逐窗 `present + swap` 稳定在 `10.6–12.1 ms`（如 `2.73+8.09=10.82`、`0.08+11.46=11.54` ms），驱动或调度压力提前落到了默认帧缓冲的 `pad`/`hud` 绘制并与 `Swap()` 互补。
- **优先级 2（单列长停顿归因）**：26 个聚焦普通户外窗（709 帧）与 9 个高绘制量窗（217 帧）中 **`long_l2_n = 0`**。唯一户外长样本落在末窗 `t=109.303 s`（22 帧 21.61 FPS），与同一窗口触发的 `kFocusLost`（`focus_lost_n=1, focus_lost_ms=108396, unfocused=1`）精确重合：`wall=82,125 µs`、`cpu=11,597 µs`、`callback=2,000 µs`、`check_bytes=80,625 B`、`max_stage=27,875 µs (draw)`（`draw=54,125`、`uniform=17,000`、`attr=5,000(vbo=2,000)`、`tex=3,000(hash=0)`）。由此确认正常聚焦态户外不存在单列长停顿，尾段停顿系切后台/任务切换所致。
- **优先级 3（三周期三分桶、第二列表非 CPU 差与间接唤醒延迟）**：普通户外 `gap3`（`162`）分桶为 `g3_late=119`（73.5%，`tr2=0, first=13.27, swap=11.17, l2=19.72, l5_sub=35.35, l5_done=36.16 ms`）、`g3_pend=39`（24.1%，`tr2=5, l5_sub=31.77, l5_done=33.62 ms`）、`g3_done=4`（2.5%，`tr2=4, l5_done=33.31 ms`）；高绘制量（`118`）为 `g3_late=92`（78.0%，`l5_done=35.10 ms`）、`g3_pend=21`（17.8%，`l5_done=33.48 ms`）、`g3_done=5`（4.2%，`l5_done=33.00 ms`）——多数三周期帧距离 33.33 ms 预算缺口仅约 `1.5–3.0 ms/帧`。聚焦普通户外全量 `l2` 组间差 `+3.30 ms`（`19.03` vs `15.73 ms`）中 `+2.89 ms`（88%）为非 CPU 时间（`cpu` `10.74` vs `10.33 ms`）；`dt1` 下 `l2` 组间差 `+2.98 ms`（非 CPU `+2.65 ms`），分阶段中 `uniform` 墙钟差最大（`4.60` vs `3.11 ms`，`+1.49 ms`）。间接等待未见内核锁争用（`relock` 均值仅 `2.7–3.5 µs`），但调度就绪排队延迟显著：普通户外 `relay`（`EPriorityMore`）`6,752` 次平均 `6.4/9.6 µs`（慢唤醒 99 次 / 1.5%），而同为 `EPriorityNormal` 的非 relay `wait_`（`2,881` 次、`3.9/f`）平均 `disp=2,203.6 µs`（慢唤醒 `1,922` 次 / 66.7%、峰值 `17.0 ms`），`arbiter_`（`11,419` 次、`15.6/f`）平均 `disp=1,216.5 µs`（慢唤醒 `5,807` 次 / 50.9%、峰值 `29.88 ms`），体现 `GpuThread` 与客体线程在单核同优先级就绪队列上的互相等待。
- **额外发现与下一步方向**：聚焦普通户外 `dt0` 三线程实测 CPU 仅 `26.55 ms/f`（`gpu 13.35 + guest 8.51 + dsp 4.69`），高绘制量 `dt0` 为 `27.83 ms/f`（`13.91 + 9.05 + 4.87`），单核总算力本身宽裕。`dt1` 显示 **`vbo_check_us = 1.75 ms/f`**（高绘制量 `1.88 ms/f`），占 `attr_us`（`3.23 / 3.39 ms/f`）的 54%–55%，其中 `IndexLimit` 对复用索引（户外 `14,221` 索引/帧）每帧做全量比对且未走页追踪；此外 `pica_cmd.cpp` 在 `gs_draws=0` 时仍对浮点常量做双份 `UniformBurst` 解码，且 `Swap()` 返回后先执行 `EndFrame`/`PerfOnFrameEnd`（`post_house 0.74/0.62 ms`）与 `PollInput`（`post_poll 0.33/0.26 ms`，全帧 `poll_us 0.79 ms/f`）再启动已入队首列表。后续（`0.4.44+`）在保留 60 Hz 与同步语义下，按单变量原则优先清理重埋点并逐项验证这些 CPU/排队开销削减。

## D87（2026-12-13）0.4.44 清理重埋点与单遍浮点常量解码同包对照

- **清理 `0.4.43` 重型诊断埋点**：恢复 `kernel.h`/`kernel.cpp` 至 `0.4.42` 的轻量 `RelayTiming`、`renderer.cpp` 移除 `PerfNowUs` 细粒度逐绘制与 `List2Tracker` 额外时间戳（消除 D86 确认的约 `0.58 ms/f` 额外 CPU 观测开销），`perf_format.h`/`perf_stats.*`/`gles2_backend.cpp` 退回 `0.4.42` 的 166 列低开销主路径并仅在末尾保留零开销焦点与新对照列（`focus_lost_n,unfocused,fast_uniforms,uniform_vecs,mirrored_vecs`，共 **171 列**）。维持 60 Hz VBlank（因 OoT3D 每 2 次 VBlank 产出一帧，实际渲染目标即 30 FPS，不可将 VBlank 降至 30 Hz）、帧缓冲依赖、GSP 完成中断、Thumb ABI 与 D84 挂机键行为不变。
- **单变量优化：单遍浮常解码与惰性 GS 镜像（`pica_cmd.cpp` / `gpu.h`）**：桌面实测树屋每帧解码 `1,240.4`、普通户外 `2,185.2`、高绘制量 `2,332.4` 个浮点常量向量，且 **100% 处于 VS/GS 共享镜像模式**，此前每帧双遍 `UniformBurst` 解码并逐向量调用 `Float24` 与 VFP 栈中转。`0.4.44` 新增 `FastUniformBurst`：
  - 将 `Float24Bits`、`UnpackFloat24Bits` 与 `StoreVsVectorBits` 全整数位内联展开，消除循环内函数调用与 VFP 栈溢出（`arm-none-eabi-objdump` 实测 `FastUniformBurst` 体内 `bl` 与 `vldr`/`vstr`/`vmov` 均为 0），并支持 `kRegVsFloatUniformData0..7` 的 `consecutive=1` 连续突发写。
  - 在 VS/GS 游标与半向量计数同步时，只对 `gState.uniforms` 解码一遍，并以 96 位 `gGsMirrorMask` 延迟记录脏槽位；遇到 `Draw` 走几何展开（`kRegGeostageConfig & 3 == 2`）、非镜像/直接 GS 浮常写、游标分叉、`State()` 或 `SetFastUniforms(false)` 时先 `FlushGsUniformMirror()` 补齐镜像，保留与旧路径完全一致的有符号零（`-0.0f`）与 NaN 载荷语义。
- **同包对照**：`perf_log=1` 时使用 `FastUniformsForWindow` 按 `01101001`（与 `DrawTimingForWindow` `10011001` 正交）切换 `fast_uniforms=0/1`，非 `perf_log=1` 运行默认全开（`1`）。真机待用户实采后按 `$PHONE/full0444/{check.py,ab.py}` 检验净收益，后续再单变量评估 `IndexLimit`/`vbo_check`（D86 第 1 优先级余项）。

## D88（2026-12-13）0.4.44 真机浮常单遍解码对照与村内走动瓶颈分析

- **归档与整体口径**：`Downloads/perf (8).csv`（151 窗 171 列，SHA-256 `2dbd6a8b7679fb4bc369511e4c678ea8f6a5b4825af88af6827473da3ad98b64`）与归档 `$PHONE/full0444/phone.csv` `cmp` 一致，`check.py` 全部恒等式通过。`history.py` 口径：树屋 17 窗 516 帧 29.89、普通户外 27 窗 763 帧 27.69（`cmd` 18.78 ms、`gap3` 16.8%、`g4=0`）、高绘制量 10 窗 262 帧 25.51 FPS（`g4=0`）。全程 151 窗 `gs_draws=0`，100% 浮点常量向量走共享镜像（树屋 `1,352.7/f`、平台 `2,168.5/f`、高绘制量 `2,312.4/f`、村内净窗 `2,861.4/f`、重段最高 `3,403/f`）。焦点追踪正常：仅末窗 `t=168.2 s`（第 150 行）`focus_lost_n=1, unfocused=1` 并伴 4 次 `long_l2`（均墙钟 `47.16 ms` / CPU `14.63 ms`），正常聚焦平台 `out`/`high` 均 `long_l2_n=0`。
- **同包对照结论（固化 `FastUniformBurst`）**：所有场景与线性回归控制下 `fast_uniforms=1` 均稳定降低 CPU 耗时：
  - **树屋**（17 窗 516 帧）：`l2_cpu` `5.18 → 4.93 ms`（`-0.25 ms/f`），`dt1 parse+cb` `3.63 → 3.16 ms`（`-0.47 ms/f`），`gap3` `8.5% → 5.3%`。
  - **平台普通户外 `out`**（27 窗 763 帧）：`fast=0/1` 总组 `27.64 → 27.75 FPS`、`cmd` `19.02 → 18.52 ms`（`-0.50 ms/f`）、`l2_cpu` `10.41 → 10.08 ms`（`-0.33 ms/f`）、`dt1 parse+cb` `5.52 → 4.86 ms`（`-0.66 ms/f`）；无逐绘制计时干扰的 `dt0` 组为 **`26.70 → 28.88 FPS`（`+2.18 FPS`）**、`cmd` `18.95 → 17.84 ms`、`l2_cpu` `10.18 → 9.80 ms`、`gpu_cpu` `13.36 → 12.88 ms`、`gap3` `24.5% → 8.1%`（`dt1 fast=1` 墙钟 `l2` 略高系前段负载波动下非 CPU 时间由 `5.69` 增至 `6.18 ms`，拆前后段第 58–72 / 83–96 行可见两组内 `fast=1` 的 `l2_cpu` 与 `gpu_cpu` 均低于 `fast=0`）。
  - **平台高绘制量 `high`**（10 窗 262 帧）：`23.50 → 26.86 FPS`（`+3.36 FPS`）、`l2_cpu` `10.90 → 10.42 ms`（`-0.48 ms/f`）、`gap3` `55.7% → 23.0%`，其中 `dt0` 达 **`23.45 → 27.87 FPS`（`+4.42 FPS`）**、`cmd` `19.99 → 18.60 ms`、`gap3` `56.2% → 14.9%`。
  - **村内走动净窗回归**：对 43 个村内净窗（944 帧）按 `draws/f`、`kverts/f`、`dt`、`fast` 做 OLS 回归（$R^2=0.9920$），`fast=1` 净降 `l2_cpu` **`-0.529 ± 0.046 ms/f`**、`gpu_cpu` **`-0.573 ± 0.081 ms/f`**（平台 + 高绘制量 + 村内共 80 窗合并，$R^2=0.9937$：`l2_cpu -0.425 ± 0.031 ms/f`、`gpu_cpu -0.520 ± 0.056 ms/f`）；村内重段 `dt1 parse+cb` 由 `7.27` 降至 `6.46 ms/f`（`-0.81 ms/f`）。
  - **决策**：`0.4.45` 固定启用 `FastUniformBurst`，移除旧双遍解码分支、`SetFastUniforms` 开关及 `fast_uniforms`/`uniform_vecs`/`mirrored_vecs` 对照列。
- **下平台进村走动（`t=114–167 s`，第 97–149 行，第 98 行起入村）瓶颈诊断**：
  - 进村累计首次编译 13 个新着色器（`total_programs` `68 → 81`，伴 18 次纹理上传；第 125 行后编译归零）。43 个无编译/无纹理上传、正常聚焦的村内净窗共 944 帧 **21.55 FPS**（`gap3 74.5%`、`vb_gap4plus=13`、`list5 36.32 ms`），均值 `110.0 draws/f`（范围 `78.9–139.2`）、`32,188 verts/f`、`skin_draws 27.2/f`，显著高于木平台（`75.4 draws/f`、`skin_draws 20.0/f`）：
    - 轻段（`<105 draws/f`，15 窗 372 帧）：`95.7 draws/f`、**`24.40 FPS`**、`list5 33.24 ms`、`g3 41.1%`、`gpu_cpu 14.31 + guest_cpu 9.23 = 23.54 ms/f`；
    - 中段（`105–120 draws/f`，16 窗 329 帧）：`111.7 draws/f`、**`20.21 FPS`**、`list5 37.02 ms`、`g3 94.5%`、`gpu_cpu 15.96 + guest_cpu 10.11 = 26.07 ms/f`；
    - 重段（`>=120 draws/f`，12 窗 243 帧）：`129.4 draws/f`、`35,398 verts/f`、`skin_draws 42.9/f`（较平台翻倍）、**`19.79 FPS`**、`list5 40.09 ms`、`g3 98.4%`，**`gpu_cpu 17.99 + guest_cpu 10.49 = 28.48 ms/f`**，叠加按固定实时率消耗约 ~13% 预算的 DSP 混音后，单核 CPU 已接近并超过 `33.33 ms` 帧预算。
  - 重段 `dt1`（`cmd 26.07 ms`）拆解：`parse+cb 7.01`（`fast=1` 6.46）、`draw 6.08`、`uniform 4.43`、`attr 4.27`、`prog 2.00`、`tex 1.94`（`hash 0.69`、`lut 0.25`）、`state 0.34 ms`。
  - 村内净窗暴露 **3 项额外高频瓶颈**：
    1. **VBO 8 帧淘汰导致转镜头重复上传停顿（`renderer.cpp:1493`）**：43 个净窗共 11 次 `long_l2` 分布在 10 个窗口，其中 6 窗（第 118、130、141、142、143、146 行）恰与 `vbo_upload_bytes = 60.8–67.1 KB` 重合（第 119 行另含 `5.7 KB`），令 `long_l2_cpu` 瞬时跃升 `+3–5 ms`（`14.53–18.31 ms`）并触发 `39.50–57.00 ms` 单列停顿及 `vb_gap4plus`；仅第 106 行（`128.00 ms` 墙钟 / `11.66 ms` CPU）属无额外上传的系统低 CPU 抢占。
    2. **`IndexLimit`/`vbo_check` 与周期校验（`vertex_cache.h:120`、`renderer.cpp:1237,1274`）**：`IndexSnapshot` 每帧对 `14.2K–16.4K` 索引（约 `28–33 KB`）做双流逐字节比对，但平台 `ebo_reuse` 仅 `4.4 KB/f`、村内重段仅 `4.3 KB/f`，约 **85%** 索引并未走 EBO 仍承受无效比对；此外每 8 帧一次的定期校验使村内重段 `l2_periodic` 达 `90.7 KB/f`（窗峰 `297.3 KB`）。
    3. **高绘制数放大效应**：重段 `129.4 draws/f` 超过 `gProgramHashes[128]`（`renderer.cpp:491`）环形槽数引发跨帧碰撞重建（`prog_us 2.00 ms`）；`skin_draws 42.9/f` 的 `cb`/`cn` 骨骼矩阵整段全量上传；开启 `fast=1` 后 `parse+cb` 仍占 `4.86–6.46 ms/f`（`cmd_bytes 189–207 KB/f`）。
- **下一阶段（`0.4.45+`）优先级**：严格保持单变量、60 Hz 与越界安全语义：① 固化 `FastUniformBurst` 并优化 `IndexLimit`/`vbo_check`（同包 `01101001` 验证：消除约 85% 非 EBO 索引的无效双流逐字节比对，仅保留稳定 EBO 快照比对并优化 `MaxIndex` 扫描）；② 放宽 VBO/EBO 淘汰帧数阈值（消除村内转镜头 `60.8–67.1 KB` 重复上传停顿）；③ 骨骼常量 `cb`/`cn` 脏范围上传、扩容 `gProgramHashes` 至 256 并缓存连续同程序、进一步剖析 `parse+cb` 与 `PollInput` 频次。

## D89. 0.4.45 固化单遍浮常、快速索引校验与 VBO/EBO 缓存扩容真机验证

2026-12-14。在保留 60 Hz VBlank、帧缓冲依赖、完成中断、Thumb ABI 与 D84 挂机键行为的前提下，发布 **`0.4.45`** 并完成桌面长跑与 Nokia 808 真机验收。

- **实现要点**：
  - **固化 `FastUniformBurst`（`runtime/src/gpu/pica_cmd.cpp`、`gpu.h`）**：无条件启用 `0.4.44` 已验证的单遍浮点常量解码与惰性 GS 镜像，移除旧双遍分支、`SetFastUniforms`/`FastUniforms`/`TakeUniformDecodeStats` 及逐向量计数开销。
  - **快速索引校验同包对照 `fast_index_check`（`vertex_cache.h`、`renderer.h/.cpp`、`perf_stats.cpp`）**：`perf_log=1` 时按 `01101001`（`FastIndexCheckForWindow` `0b10010110u`）与 `draw_timing` 正交交替，其余模式默认启用。`IndexLimit` 仅在 `Draw()` 返回 EBO 候选缓冲后将 `(indices, count, shorts)` 提升写入 `IndexSnapshot`，使非 EBO 绘制免除双流拷贝与逐字节比对；同步新增 32 字节展开 ARMv6 SIMD `MaxIndexFast`（`usub16`/`usub8`/`sel` + `pld` 与非对齐前导剥离）与零栈溢出 32 字节 `MatchesFast`（4× 8 字节 XOR-OR + 双路 `pld` + 对齐路径无 `blx memcmp`）及 `ObserveFast`/`UpdateFast`。171 列 CSV 第 169–171 列调整为 `fast_index_check,index_scan_bytes,index_cmp_bytes`。
  - **以空间换时间扩容 VBO/EBO 缓存（`renderer.cpp`）**：在 128 MiB Symbian 堆上限内将静态几何缓存由 8 帧淘汰扩至 `kVertexBudget = 8 MiB`（`1024` 项）、`kIndexBudget = 2 MiB`（`512` 项），常规滞留阈值扩为 `180` 帧（超过 75% 预算时回退 `30` 帧，每 8 帧或软压力下在 `EndFrame()` 清扫），并用 `DropBuffer()` 精准失效对应属性绑定缓存。
- **构建、反汇编与桌面长跑验证**：
  - **`oot3d.exe`**（`1,031,504` B，SHA-256 `b1e17c1078432140f7a8c124344b957c8a710d695d17618f55b78a2e71703b64`，128 MiB 堆已验）；**`OoT3D-0.4.45.sisx`**（`1,034,532` B，SHA-256 `1750728bae7308ec304848f1b51957e0b35f0b4e7d43708c097633d15728d5f3`，三目标设备签名已验）；`pytest -q tests` 65 项全通过（`-Wall -Werror`）。
  - ARM 反汇编确认 `FastUniformBurst` 零 `bl`/VFP、`MatchesFast` 循环零栈溢出、`MaxIndexFast` 内循环无逐元素分支。
  - Mac 本地 Qt EKA2L1（`0xE56EBA06`）连续长跑（`$PHONE/full0445/move.csv`，29,989 窗，含树屋 709 窗 13,182 帧、户外 29,127 窗 611,777 帧、高绘制 19 窗 447 帧）：`desktop.log` 0 报错、`{in,out,fairy,move}.png` 画面正常、存档三文件 SHA-256 与跑前一致。`fast=1` 下室内 `index_cmp_bytes` `11.3K → 0.0K`、户外 `27.7K → 4.4K` 且 `ebo_reuse_bytes` 精确一致（`4.4K == 4.4K`），`dt1 attr` 由 `0.59 → 0.50 ms`。（注：长跑第 10131 窗 `t=10,445 s` 偶发 1 次旧有 `NowUs()` 无符号减法下溢导致 `gap3_l2_uniform_us = 2^64 - 3936`，其余 29,988 窗及全部新增列 169–171 恒等式 100% 通过。）
- **808 真机实测（`Downloads/perf (9).csv` → `$PHONE/full0445/phone.csv`，160 窗 171 列，SHA-256 `a2b79ba387e88c6e547bd725b3572b1d9438d9bcaf4b9b8512d1661ca817008b`，`$PHONE/full0445/check.py` 160/160 恒等式通过）**：
  - **全标准场景刷新历史最好成绩（`$PHONE/full0438/history.py`）**：树屋（11 窗 336 帧）**30.01 FPS**（`g3 0.9%`、`g4=0`、`ll2=0`）；普通户外（34 窗 1,001 帧）**29.00 FPS**（超 `0.4.44` +1.31、超 `0.4.42` 原纪录 28.01 +0.99；`cmd 17.78 ms`、`l2_cpu 9.90 ms`、`g3 6.9%`、`g4=0`、`ll2=0`、`gpu_cpu 12.86 ms/f`）；高绘制量（8 窗 226 帧）**27.85 FPS**（超 `0.4.44` +2.34、超 `0.4.42` +0.54；`g3 15.5%`、`g4=0`、`ll2=0`；`dt0,fast=1` 达 **29.04 FPS**）。
  - **`fast_index_check=1` 全场景同包净收益**：`indoor` `l2_cpu 5.51 → 5.21 ms`、`icmp 11.0K → 0.0K`；`out` `l2_cpu 10.04 → 9.77 ms`、`cmd 17.95 → 17.62 ms`、`dt1 attr 2.91 → 2.62 ms`、`icmp 27.9K → 4.4K`（`-84.2%`，`ebo 4.4K == 4.4K`）；`high` `27.64 → 28.06 FPS`、`l2_cpu 10.53 → 10.18 ms`、`g3 17.0% → 14.0%`；村内 56 净窗（`1,362` 帧）`23.59 → 23.97 FPS`、`g3 54.1% → 48.5%`、`dt1 attr 3.54 → 3.27 ms`（满频 20 窗 `3.43 → 3.04 ms`）、`icmp 25.8K → 3.5K`。控制 `draws`、`verts`、`vbo_check_bytes`、`draw_timing` 与 `probe_cpu_us` 做 OLS 回归：村内（56 窗，$R^2=0.8338$）`fast_index_check=1` 净省 `l2_cpu 0.481 ± 0.130 ms/f`、`gpu_cpu 0.533 ± 0.154 ms/f`；平台+村内合并（99 窗，$R^2=0.8828$）净省 `l2_cpu 0.314 ± 0.086 ms/f`、`gpu_cpu 0.307 ± 0.105 ms/f`。
  - **VBO/EBO 扩容消除村内转镜头重传停顿**：村内 56 净窗共仅 `long_l2=3`、`g4=4`、`vup=0.08 KB/f`（对比 `0.4.44` 43 净窗 `long_l2=11`、`g4=13`、6 窗 `60.8–67.1 KB` 重传）；仅第 152 窗出现 1 次 `60.8 KB` 上传（`g4=1, ll2_cpu=17.27 ms`），其余 2 次 `long_l2`（第 122、130 窗）均 `vup=0.0 KB`。
  - **识别出村内短时 DVFS 降频段**：第 127–135 窗（`t=144.9–153.2 s`）`probe_cpu_us` 由基线 `183 µs` 升至 `213–244 µs`（+17%–33%），在接近绘制量（`D=100.8` vs `98.3`）下令村内由满频 43 窗 **24.81 FPS**（`cmd 19.87 ms`、`l2_cpu 11.15 ms`、`g3 40.8%`）跌至降频 13 窗 **20.38 FPS**（`cmd 24.57 ms`、`l2_cpu 13.06 ms`、`g3 93.4%`）。末窗（第 159 窗，`t=178.0 s`）切任务管理器退应用复现 `focus_lost_n=1, unfocused=1`。
- **`0.4.46+` 下一步方向**：① 固化 `fast_index_check`（移除开关与旧双流比对分支）；② 针对 `0.4.45` 剩余高频开销做单变量削减——(a) 放宽稳定资源 8 帧定期校验周期（当前平台/村内 `l2_periodic_bytes` 仍占 `74.1–76.6 KB/f`、`vbo_check_bytes 39.5–42.5 KB/f` 与 `tex_hash_bytes 71.6–71.8 KB/f`，而脏页触发 `page_bytes = 0.0 KB/f`），(b) 优化 `parse+cb`（`4.38–5.65 ms/f`）命令字解码分派，(c) 扩容 `gProgramHashes[128] → 256` 并缓存连续同程序（村内 `phit 91.9%` vs 平台 `98.4%`）及 `cb`/`cn` 骨骼脏范围上传；③ 为 `NowUs()` 计时减法补齐无符号下溢保护。

## D90. 0.4.46 固定快速索引路径，比较稳定资源复查周期

- D89 的 808 对照支持保留快速索引路径。移除旧分支和切换接口，保留逐元素测试基准。索引最大值仍要求完整比对或扫描，不能沿用纹理和 VBO 的周期复查。
- 仅在 `perf_log=1` 时，CSV 第 169 列改为 `long_recheck`，按 `01101001` 循环（0 为 8 帧，1 为 16 帧），与逐绘制计时交叉均衡。两组共享按字节分配的 16 个复查时隙，短周期折叠为 8 个。缩短周期后，已逾期资源在下次使用时立即检查，切换首帧可能集中复查，分析每窗尖峰时需留意。
- 只有连续使用、上次复查一致且页版本未变的资源可跳过检查。未通知的写入可能最多多延迟 8 帧才被识别，常规模式仍用 8 帧。桌面用 `cache_mode=2` 强制验证每次复用，真机另对照 CPU 时间、三周期帧与画面，不能由字节量推断帧率收益。

## D91. 0.4.47–49 第二列表内存回放诊断

- 0.4.46 村内慢帧第二列表墙钟多 3.73 ms。先隔离这一个列表，使用同一 GLES 上下文、已链接程序和目标，捕获时复制解析器初态、半向量、跳转列表及按读取顺序访问的纹理、顶点、索引。资源按地址、长度和内容去重，回放时校验地址、读取长度和消费顺序。目标只保留原绑定，回放前清除非下屏目标，不重建原帧深度和颜色。恢复解析器时推进版本，避免误复用上次末尾的常量。
- `gpu_bench` 缺省为 0。1 为横屏左上角触发，>1 为按上一帧游戏绘制次数自动触发。等到连续六帧五列表、跳过隐藏下屏、无程序编译和普通纹理上传后测试下一帧第二列表。触发后不再向客体报告该列表完成，独占 GPU 线程做离屏测试，结束关闭进程。音频及其余线程仍可能竞争 CPU。0.4.47 自动阈值 72 在标题动画也会触发，0.4.48 起优先手动指定位置。
- `E:\oot3d\gpu_bench.csv` 只有计数和微秒，原始数据不落盘。capture 行记录实际列表调用数，时间为占位。full、no_draw、small、parse、repeat 各预热 3 次、计 8 次。small 仅缩小视口两轴，剪裁框和 FBO 不变。parse 仍保留寄存器副作用。每轮单列 glFinish 只用于诊断，不含 Swap、客体节拍和清屏准备。submit_us 包含解析及驱动提交，finish_us 是尾部等待，cpu_us 是两段合计的渲染线程 CPU。各值不能直接换算 FPS。
- draws、uniforms、texture、attrib、toggle、program、buffer、fbo、upload 分别计实际绘制、常量设置、绑定纹理、顶点指针和固定值、能力和属性启停、绑定程序、绑定缓冲、绑定 FBO 及缓冲和纹理上传调用。commands/resources 为快照字节数（含对齐）。计数不含窗口合成及回放准备。缓存、版本与入口状态会使 capture 和 full 不同，比较各组应先核对 full 与 repeat。

## D92. 0.4.50 分离绘制规模和状态提交成本

- 保留 D91 的上下文、第二列表、三次预热和八次计时。full / half / quarter / tiny / clip / small / parse / repeat 后才执行 no_draw / no_uniform / no_attrib / neither / no_draw_end，所有省略状态设置的组都不绘制，防止使用不完整状态。后五组以 no_draw 和 no_draw_end 为对照，比较渲染线程 CPU。no_attrib 仅省略指针及固定值提交，属性启停、缓冲绑定和前置解析保留。neither 同时省略 Uniform 和属性设置，仍有其他 GL 调用。
- half / quarter 只截短最终 Draw 的 count，三角形列表向下对齐三的倍数，至少保留一个原有三角形，tiny 最多三项。索引扫描和顶点流准备仍按完整范围做。vertices 是实际提交的 count 之和，含重复索引。clip 使用空剪裁区，驱动可能提前跳过工作，无法单独归因为片元。保持原程序和输入活跃性，未替换 VS/FS。
- adjacent 表示相邻 Draw 间无程序重新绑定，unchanged 再要求记录的常量、纹理、属性、启停、缓冲、FBO 和上传计数无变化。未比较完整固定状态、图元拓扑或索引连续性，不代表可安全合并。13 组加 capture 和表头共 106 行，19 列。

## D93. 0.4.51 交错回放与提交阶段计时（2026-12-14）

- 0.4.50 真机连续完整组的 88/198 ms 尖峰分别集中在尾部等待和提交。分组跑完再比较容易把时间漂移算成收益。保持 D91 的入口和触发条件，默认 `gpu_bench=1` 用同一条第二列表，完整预热 3 次，12 轮 × 13 个位置。每轮偶数位为完整绘制，奇数位为 6 个变体，前六轮循环移动，后六轮反序移动。每个变体在每个奇数位置出现两次。另设 `gpu_bench_legacy=1` 复跑 D92 的顺序与组别，新版计时和字段仍生效。
- draw75/50/25 按原始绘制序号对 4 取余并逐轮旋转，每四轮每个绘制位置分别保留 3/2/1 次。no_draw 全跳，tiny 全保留但每次最多三项，profile 完整绘制并加密计时。统一在实际 glDrawArrays/Elements 入口过滤，保留解析、索引和顶点准备、资源读取、Uniform、属性和缓冲绑定，记录 candidates 及实际 draws。减 Draw 也会改变几何、片元和遮挡，不能简单把差值除以次数当作固定驱动开销。
- 保留前 19 列。slot、phase 为轮内位置和轮换相位（从 0 开始）。prep_us 覆盖清屏及其 glFinish、缓存推进、恢复快照和初始客体 CPU 读取。submit_us 包括解析与提交，finish_us 仅覆盖末尾 glFinish 及计时边界。各阶段配套 *_cpu_us 为渲染线程 CPU。cpu_us 仅合计提交与尾部等待。沿用 UniversalTime 与 GetCpuTime，墙钟回退报错，CPU 不可用记 -1。计时分辨率和读取顺序会带来误差。
- peak_stage / peak_at / peak_us / peak_cpu_us 记录提交内墙钟最长片段、结束位置（从 1 开始）、墙钟及线程 CPU。常规组每 16 个原始绘制位置标记一次（1），profile 改为逐次分隔 glDraw 前准备间隔（2）与 glDraw 调用（3），4 是末尾剩余段。仅 profile 累加 draw_us 和 draw_cpu_us，计时本身会扰动数据。guest_cpu_us 为提交与等待两侧加锁采样的客体线程 CPU 增量，svcs、mixes 为同段客体 SVC 和混音次数，probe_cpu_us 在计时外测固定算术，check_bytes 为顶点流校验与纹理哈希字节，索引比对另计。计数能提示竞争，不能单独证明阻塞原因。
- capture 先落盘，预留计数缓冲，所有计时结束或失焦中止后再写回放行，异常中断可能只有 capture。默认 158 行 37 列。`tools/gpu_bench.py` 检查次序、输入、状态调用量、四轮顶点覆盖与时长，再取前后 full 均值减对照的配对中位数，报告快于均值和同时快于两侧的次数，列出最慢样本。结合基线差异判断稳定性。无 Swap，不作 FPS 推断。

## D94. 0.4.52 对齐限制与完整绘制对照（2026-12-14）

- D93 实测减半 Draw 与保留 Draw、仅画至多三项均有收益。两项都会减少覆盖，不能把差值直接分配给顶点或片元。森林平台桌面抓帧中有 24,399 / 29,891 个索引使用混合顶点源。最大的 6,936 项批次有三个已缓存顶点流，唯独 9,759 字节的三分量字节流首址模四余二，致使全批无法走 EBO。先用原画质、原绘制顺序验证数据路径。
- 配置 `packed_streams=0` 沿用旧条件。1 额外缓存首址未对齐到四字节、单一 BYTE/UBYTE 三分量、偏移零、步长和有效宽度均为 3 的流。沿用 1 KiB 至 128 KiB 范围和原有预算，快照分配在堆上，上传偏移为零，逐次全量核对新增流。不改变既有对齐流的脏页策略。2 为本次测试包默认，允许新流参与 EBO，并接受两字节对齐的 16 位索引。只在全体活跃数组均有 VBO、索引经过跨帧验证时使用 EBO，每次完整比对后才可复用最大值，内容变化立即失效。扩展索引条目在旧路径中不参与比对。错位输入在小端 ARM 上拼接对齐的字，前导和尾端均限制在有效范围内。
- 默认 `gpu_bench=1` 入口沿用 D93，先以 indexed 预热 4 次，再按 8 轮 × 13 位置离屏回放。偶数位置均为 base，奇数位置在 packed、indexed 间交替，每轮反转起始顺序。三组均保留所有绘制和原始 count。最初 5 个位置的设计与桌面每 15 次回放的停顿重合。13 个位置使三组均匀覆盖 8 帧定期校验的各个相位，仍需结合基线离散度和慢样本判断。gpu_bench_legacy=1/2 分别保留 0.4.50/51 的回放顺序，使用新表头。
- 追加 packed_bytes（实际用到的新流字节，可重复计）、ebo_indices、ebo_draws（实际提交给 EBO 的项数与次数）、index_cmp_bytes（回放期间索引校验范围，capture 记零）。共 41 列，默认含表头 106 行。工具同时校验两版交错日志，检查组内覆盖、输入与绘制量不变，允许组间绑定缓冲和属性计数不同。每组单独统计两侧基线均值减本组；每连续两次变体再对上述差值作差，评估额外启用 EBO 的收益。固定资源回放能把部分动态数据提升为稳定缓存，需用同次 perf.csv 复核实际游戏。

## D95. 0.4.52 保留索引路径，0.4.53 分开测提前提交和覆盖混合（2026-12-14）

- D94 的 indexed 在 808 原绘制量下相对 base 的渲染线程 CPU 配对中位数省 0.412 ms，24 组中 23 胜 1 平。保留 `packed_streams=2`。相对 packed 单独放宽 EBO 的增益主要在 CPU，额外校验和绑定有成本。固定列表不含 Swap，不能据此承诺整帧提升。
- 最后 122 帧每帧 95 Draw，首次入队仅需 0.16 ms，排队 15.60 ms，其中 14.81 ms 落在上一帧呈现到 Swap 返回区间。第五列表回调返回距上一请求 41.26 ms，之后等待 8.57 ms，传输后等待为零。测试第五列表完成后及早发出一次 glFlush，让驱动有机会在这段空档执行。保留先发 kP3d、原先的列表计时终点、客体事件顺序和 60 Hz 节拍，游戏内不调用 glFinish。费用单记，需结合队列和整帧核对是否把等待移到别处。先排除 CPU 算力和混音负载漂移，再谈因果。
- 仅主屏有绘制、跳过下屏、截至列表五无编译和普通纹理上传时符合条件。按已完成的 CSV 窗口轮转关、开、开、关，采样全程 `perf_log=2`。未填 `early_flush` 时只对新版 `gpu_bench>0` 自动轮转。显式 0 关、1 开、2 轮转，正值强制全计时。perf.csv 末尾追加 early_flush、flush_eligible、flush_calls、flush_us、lead_n、lead_us。lead 仅在未合并且恰好五列表、时间戳有序并符合条件时统计回调返回到本次 Present 请求的时间，包含调用开销。Swap 计本窗，下一帧的排队和列表五时长受前一帧影响，每次切换边界有一帧跨组。
- `tools/flush_bench.py` 先核对完整原始文件的开关相位，再按原四窗分组。--start 和 --end 以数据首行为 1，含两端。排除切后台、合并、编译、上传和时序不全的组，要求每帧 Draw 均值极差不超过 1，顶点或索引项不超过 128。输出开减关，展示每组算术探针，保留长帧。若没有足够的稳定组，只报告覆盖和原始分段，不拼接不同场景或按 FPS 筛组。
- 第二列表离屏回放独立对照。仅普通片元模式且 RGB、Alpha 均为 ADD(ONE,ZERO) 时，direct 关闭混合，其他操作完全保留。游戏始终沿用原混合。4 次交替预热，8 轮各 13 个位置，偶数为 blend，奇数为 direct。共 48 个两侧配对的变体。追加 copy_draws、bypass_draws、blend_calls（方程、因子和颜色的实际设置次数，启停仍计 toggle）。输入、顶点项、缓冲和其他状态次数须一致。无候选时只测噪声。gpu_bench_legacy=1/2/3 可选 0.4.50/51/52 顺序。默认两项实验分时运行，日常配置都不启用。

## D96. 0.4.54 停用提前提交和覆盖直写，实跑与离屏都对照短流合并（2026-12-14）

- 0.4.53 真机村内连续 429 帧开关两组同为 20.01 FPS，第五列表平均完成 38.02 ms，均晚于 33.334 ms。直写覆盖 35/118 Draw，配对中位墙钟省 0，线程 CPU 多 0.038 ms。删除两项实验的运行时代码和配置，分析工具保留对旧日志的兼容。保留 0.4.52 已验证的 packed_streams=2。
- 原先任一有效流小于 1 KiB 就使该绘制无法全用 VBO，也失去 EBO。试将同一次索引绘制的短流与其余密排流放进一块 VBO，保留属性格式、步长、绑定顺序和原有索引。只允许 128–65536 项可缓存索引、最多 1024 个顶点、2–12 个有效单字段流、自然对齐、有效位置互异、至少一条短流且合计含补齐不超过 8 KiB。几何展开、复杂布局等仍走原路径。每段起点按 4 字节对齐。使用第一源地址和带独立标记的总长度作为候选键，共享原缓存预算。每次逐段核对全部有效字节，变动时重新打包并用客户端指针，跨帧一致才上传，命中不再复制。索引仍完整校验。合并后的 EBO 可保持绑定到下次切换，客户端索引、删除和呈现前恢复零绑定。
- 日常缺省关。gpu_bench>0 且未指定旧回放或手动开关时，实跑按四个窗口关、开、开、关切换。group_streams=0/1/2 分别强制关、开、轮转，正值启用全计时。离屏独立预热 8 次，8 轮每轮 13 个位置，偶数 separate、奇数 grouped，48 个两侧对照。gpu_bench.csv 仍为 44 列，末三列改为 group_draws、group_indices、group_bytes，统计已用合并 VBO 的绘制、索引项和含补齐的字节数，EBO 覆盖单独核对。额外绑定和全量比较可能抵消收益，只有真机整帧和回放都支持才考虑默认开。
- perf.csv 前 171 列保留，末 11 列为开关、上述三项、draw_peak_stage/at/program/us 和 long_l2_svcs/mixes/mix_us。复用已有逐绘制时间戳，按窗保留最慢一段的阶段、帧内程序查询序号、程序编号和耗时。1–6 依次为程序、常量、纹理含 LUT、固定状态、属性含索引准备、绘制。覆盖该窗所有列表，可能包含抢占和驱动等待。另在第二列表边界取累计计数差，仅对已有长列表样本累加客体 SVC、DSP 混音次数和混音墙钟。边界可能跨混音块，不能将该窗峰值直接归到特定长列表，也不能从重叠推断因果。
- tools/flush_bench.py 保持旧版判据。0.4.54 村内静止仍有粒子变化，预先将四窗每帧均值极差上限定为 4 Draw 和 256 项。要求完整首、第五列表时序和两开窗都实际命中，剔除编译、普通纹理上传、失焦或合并呈现。保留慢帧和 VBO/EBO 上传费用。先核对完整自动轮换文件，再按原始窗口范围比较。每组报告开减关，窗口边界允许上一帧的 Swap 影响下一帧排队。无匹配组不拼凑 FPS 收益。

## D97. 引擎级渲染 HLE 先测等价 GLES 直接提交（2026-12-14，方案建议）

- 按用户要求评估并记录[引擎级 HLE 方案](engine-hle.md)。0.4.53 村内 429 帧中第五列表平均在 37.427 ms 入队，回调返回 38.018 ms。第二列表 21.886 ms，其中六个已计时绘制阶段之外只有 4.609 ms，含回调和调度。仅绕过寄存器解析缺乏达到 30 FPS 的依据。实跑关键路径先以净省约 6 ms 为目标，另追踪长停顿。
- 建议先在现有第二列表回放中，以相同 GL 初态、内容和顺序比较原路径与预解析后的直接提交。分开量化固定资源、动态更新及客体构造三部分，先测时间覆盖，再选择稳定的网格与材质提交边界。保留原 GPU 线程、GSP 队列、中断和节拍。无清晰净收益时停止扩大接管范围。
- 仅决定验证顺序。0.4.54 继续独立收数，0.4.55 为拟议对照版。未确认 AQEW 引擎入口，未修改运行时、补丁契约、SPEC 或验收门禁。若后续确需扩展 v6 补丁格式，按仓库规则单独确认。

## D98. 用房间资源核对命令列表，按实际覆盖选择替换入口（2026-12-14，方案建议）

- [参考实现与本地清点](engine-hle.md#参考项目对替换位置的影响)支持保留 D97 的等价回放。TriAevum 将网格命令提交和 PICA 渲染分别验证，noclip 拆分房间、几何及动画。建议用同一捕获在计时外关联 AQEW 的房间网格，按独立区间验证。优先找完整图形库提交，无法形成独立区间时再看房间绘制。复用当前 GPU 线程、资源和状态缓存，保留 GSP 事件、PICA 末态和原路径。
- `spot04` 房间 0 的 9 个初筛候选使用 9 份不同的纹理内容。先验证跨帧复用，再单独测单骨骼光照与雾程序。暂不将静态合批或骨骼压缩计入收益。按 3 倍加速估计，净省 6 ms 至少要覆盖 9 ms 的可缩短耗时。资源占比不能证明这一点。没有新增 AQEW 入口、运行时改动或性能结论。

## D99. 跳过 A/B，直接找引擎入口；首版钩子只做影子统计（2026-12-14）

- 用户暂时无法上真机，要求跳过 D97 的同画面 A/B，直接推进引擎级 HLE，先在桌面 EKA2L1 跑通树屋、平台和科奇里村。
- 桌面实测推翻了“每帧跳转到静态子缓冲”的假设：标题、树屋共 1,500 张列表里没有一次 CMDBUF_JUMP，客体每帧内联写出全部命令。按 48 字节块比对一帧 77,888 B 的列表，91% 的内容能在客体堆里找到原样副本，地址不连续，是加载期预构建的材质和网格命令块。详见[侦察结果](engine-hle.md#6-aqew-渲染路径侦察)。
- 入口改由运行时按地址安装：函数首条指令换成等长 `B` 到跳板区末尾的每钩子桩，桩进入 `oot3d_hook_dispatch`，未接管时执行被替换的那条指令后回到入口 +4。安装前核对原字和“不读 PC”，不一致即中止。这仍是等长原位补丁，不改 v6 补丁格式、`patch_format.{h,py}` 和重定位。钩子表只适用 AQEW，由 `engine_hle` 开关控制，默认关闭。
- 首版只做影子统计，不改变客体或渲染行为。真正跳过客体命令构造前，按 engine-hle.md 第 3 节逐项核对副作用；若要把钩子表并入补丁文件，再按项目规则确认格式变更。

## D100. 路线 A 第一版：绘制备忘（2026-12-14，已暂缓并撤回）

- 0.4.55 的绘制备忘按引擎或几何身份缓存 `GetTarget`、`GetProgram` 的结果。桌面审计通过，命中约 98%。但它只覆盖程序和目标推导，估计每帧净省 0.5–1 ms。
- 用户判断收益太小，这条路暂缓。备忘代码已从渲染器撤回，引擎钩子和标记保留作诊断用。0.4.55 包里仍含这版缓存，默认关闭，不影响默认路径。

## D101. 按“块”建模命令流（2026-12-14，已修订）

- 大部分命令每帧通过“开始”`0x0031DCBC` 和“结束”`0x003177D0` 直接写进帧列表。最初认为不存在回放，这一点是错的：静态房间网格的绘制记录由 `0x0014E3E0` 从堆里的预录描述符拷进列表，另有 6 个函数直接写列表指针。见 [engine-hle.md 第 9 节](engine-hle.md#9-回放函数与块级量化2026-12-14桌面-engine_hle3)。
- 后续以“开始/结束”块作为身份和缓存的单位，优先评估块级翻译缓存，再评估静态块合并。实现前先量化：块翻译缓存命中时能省多少，以及块以外的进入状态有哪些。

## D102. 结构级翻译缓存和绘制合并都不做（2026-12-14）

- **翻译缓存：** 808 `gpu_bench` 第二列表（约 100 次绘制）的渲染线程 CPU，解析 2.1 ms，不画时 7.4 ms，完整 11.3 ms。解析里 f24 转换和读命令字省不掉。纹理、程序、顶点各阶段已有快路径。估计命中后净省不到 1 ms，用户事先定的门槛是 1 ms 以上，所以不做。
- **绘制合并：** `cmd_stats=3` 在村内走动时逐次比较相邻绘制。只有约 12% 的相邻对除地址和常量外完全相同，而且大多是骨骼常量不同的蒙皮绘制。约 80% 的相邻对纹理不同。即使允许整张列表任意重排，也只有约 28% 的绘制和列表里某个更早的绘制同状态。合并最多省约十分之一的绘制，量级同样在 1 ms 左右，并且重排有混合和深度顺序风险。
- 结论：引擎侧的 30 帧缺口不在可缓存或可合并的重复工作上，每次绘制的状态基本都是独有的。下一步需要另找方向，并先征求用户意见。详见 [engine-hle.md 第 10 节](engine-hle.md#10-绘制合并的可行性2026-12-14桌面-cmd_stats3)。

## D103 延后 Swap 保留为开关，默认关（2026-12-15）

0.4.59 的真机数据显示，`eglSwapBuffers` 的 12–13 ms 阻塞是在等合成器释放缓冲（我们已经设了 `SetSwapInterval(0)`）。把它挪到空闲时段后，阻塞只剩约 1.4 ms。但下一帧的列表 1 仍要排队约 11 ms，因为渲染线程（`EPriorityNormal`）抢不过 VBlank 后的游戏线程（`EPriorityMore`）。村内 FPS 只从 20.0 到 20.7，平台从 23.8 到 26.6，所以这个开关保留但默认关闭。村内单核 CPU 合计约 33.6 ms/帧，即使调度理想也超过 33.3 ms，提速必须先降渲染线程的 CPU 开销。

## D104 先用采样剖析定位渲染线程 CPU，再动手优化（2026-12-15）

渲染线程的候选优化分算法、空间换时间、ARM11 特性、硬件加速四类，见 [cpu-optimization.md](cpu-optimization.md)。单项预计只有 0.2–2 ms，现有计时分不清“驱动”和“其余准备”的内部构成，凭推测排序容易做无用功，所以先上 1 ms 采样剖析（0.4.60）。采样器只读 `RThread::Context` 和本进程的线程栈，不改变游戏行为；开关默认关。

## D105 第一批渲染线程优化先做命令解析和顶点比对（2026-12-15）

0.4.61 真机剖析显示，渲染线程每帧约 15 ms 里，命令解析（`RunCommandList` + `Write`）约 4.3 ms，顶点比对约 1.7 ms，大部分时间停在读游戏内存的缓存未命中和寄存器分派的长串比较上；驱动没有 VAO 和 mapbuffer 扩展。所以先做不改变语义的三项：命令表预取、寄存器写入查表、顶点比对深预取，放在 `cpu_opt` 同包轮换开关后面（0.4.62），真机确认收益后再定默认值并删掉旧路径。另：单核 CPU 只用到约 66%，帧率还受渲染链路串行时长（解析 + 驱动 + Swap 阻塞约 10 ms）限制，CPU 降下来的收益要看真机 FPS 才能下结论。

## D106 cpu_opt 默认开启（2026-12-15）

0.4.62 真机同包轮换：渲染线程 CPU 平台 −0.32±0.08、村口 −0.50±0.10 ms/帧，FPS 无显著变化，画面无异常。三项都不改变计算结果（差分测试覆盖寄存器写入），所以默认开启，保留 `cpu_opt=0` 回退。收益只有约 3%，说明在内存等待上做微调空间有限；后续优先看驱动调用（约 3.4 ms）和 Swap 阻塞（约 11 ms）。

## D107 defer_swap 默认开启（2026-12-15）

0.4.62 真机 `defer_swap=2` 配对对照（`cpu_opt=1`、全程计时）：平台 +1.26±0.46 FPS，村口 +0.78±0.45 FPS，Swap 阻塞从约 10–11 ms 降到约 4 ms，没有异常。默认改为 1，保留 0 回退。

## D108 已定默认的开关连同旧路径删除；渲染线程优先级做同包对照（2026-12-15）

`cpu_opt`（D106）和 `defer_swap`（D107）已有真机结论，按用户要求删除开关和旧路径，控制代码复杂度。之后的同包对照都用 `AbForWindow`（`00110011`）轮换，结论定下后同样删除旧路径。下一项对照是渲染线程优先级：0.4.62 显示第一张命令表在 VBlank 后排队 10–12 ms，渲染线程与游戏主线程同为 `EPriorityNormal`，抢不到 CPU。提到 `EPriorityMore` 后，命令表一到就能开始转换，GPU 也能更早开画；风险是游戏逻辑被推后，以及与音频输出线程同级。

## D109 渲染线程不能高于游戏主线程（2026-12-15）

0.4.63 真机：渲染线程提到 `EPriorityMore` 后平台从 27.1 掉到 20.8 FPS，村口从 22.1 掉到 20.1，CPU 占用反而下降。游戏逻辑一旦被推后就错过 VBlank 节拍，整帧掉到 3 周期。所以帧率的关键路径是游戏逻辑按时交出命令表；提高优先级的选项删除，0.4.64 反过来试 `EPriorityLess`。

## D110 渲染线程保持与游戏主线程同级（2026-12-15）

0.4.64 真机：渲染线程降到 `EPriorityLess` 后，平台 −1.3、村口 −1.1 FPS。结合 D109，同为 `EPriorityNormal` 轮流用核最好。`gpu_priority` 开关和 CSV 列删除。

## D111 音频混音核心按 OoT3D 实际负载重写，半速混音做成开关（2026-12-15）

- **方向：** 用户要求停查 GL 驱动，转向音频。混音线程在 808 村口每秒约 130 ms CPU，而且优先级高于游戏，每次唤醒都排在游戏逻辑前面。
- **精确优化：** 输出必须与旧实现逐位一致，由随机流量的黄金哈希锁定，并在 Unicorn 的 ARM1176 上用 runtime 的编译参数复核 DSP 指令路径。
- **半速混音：** 会改变音质，所以做成 `audio_lite` 开关，由用户听过、真机对照后再定默认值。只降内部混音率，缓冲位置和状态必须与原速率一致，否则会影响游戏的音频时序。
- **硬件解码：** 不可行。808 的 DevSound 只提供 AAC/MP3/AMR 等编解码，游戏用的是 DSP ADPCM。而且 24 个声部要逐样本报告播放位置、有效果总线，还要把中间混音交还游戏，这些只能在 CPU 上做。
- **预烘焙：** 不可行。把 ADPCM 预解码成 PCM 会使声音数据变成 3.5 倍，游戏的声音堆放不下；而且游戏按 ADPCM 解析自己的波形头，改它要改游戏数据。编译期能做的只有常量表（打包的多相系数）。
- **编译选项：** 不改。808 实测 runtime 的 CPU 时间有 98.6% 已在 ARM 代码里，剩下的 Thumb 是 SDK 库函数。-O3 在手工优化后的混音核心上没有收益，对其他文件还要承担代码膨胀和 I-cache 压力。

## D112 半速混音作为默认（2026-12-15）

0.4.66 真机：用户听不出差别；半速使混音时间少 19%，DSP 线程 CPU 少约 1.3 个百分点，FPS +0.25±0.23（不显著）。省 CPU 而且听不出差别，所以设为默认。按“默认开启后清理开关”的原则，删除 `audio_lite` 配置键和 CSV 列。
