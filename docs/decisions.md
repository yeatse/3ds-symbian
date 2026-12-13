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
