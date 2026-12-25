# 开发主线

## 现状（2026-12-20）

- 游戏在 808 上可以从标题一路玩下去：图像、触控、声音、存档都正常，声音质量用户已认可。
- 帧率（0.4.79–0.4.86 真机）：树屋和户外平台 30，村内约 27.6，水之神殿入口游泳约 27.4（视口外剔除后）。
- 0.4.102 在 0.4.101 的基础上合入矩阵简化、无效光照裁剪、零尾权重、TEV 恒等阶段、无雾判定和高复用蒙皮预混。无新增配置项。
  808 实测有[长停顿和自动跳帧](performance.md#长停顿和自动跳帧)，仍需确认蒙皮动作与雾边界。
- 0.4.103 的两份 808 [慢调用和线程唤醒](performance.md#慢调用和线程唤醒)记录显示，单张命令列表的长停顿集中在
  新程序创建窗口。第二份复现了无新程序时持续数秒的重卡，主要表现为 GSP 解锁到返回期间同优先级线程一起延迟。
- 0.4.104 将前台进程提高到 `EPriorityHigh`，保留各线程原有的相对优先级。启用[着色器程序复用与预热](performance.md#新程序的生成与链接)
  和[刚性蒙皮常量压缩](performance.md#刚性蒙皮常量上传)。808 上约 485 秒的记录未复现成片调度延迟，预热 16 个程序用到 14 个。
  [长列表仍集中在程序首次绘制](performance.md#慢调用和线程唤醒)。另有一次诊断写盘阻塞 537 ms，五段近 1 FPS 的低谷中渲染线程主要在等新任务。
- 0.4.105 清理调度探针、已完成实验的统计和计时分支。常规日志只记录帧、命令及少数仍需定位的 GL 调用，
  二进制日志改用双缓冲异步写。首次绘制、资源分配及每 32 帧的 GL 查错仍然保留。
- 0.4.106 是移除全部 `glGetError` 的测试包。仍检查着色器编译、程序链接和帧缓冲完整性，但 GL 1285 等错误可能不再被及时发现。
- 0.4.107 在 0.4.106 基础上移除自动跳帧。晚到的帧之后照常绘制和呈现，保留第二个 VBlank 最多推迟 3 ms 的处理。
  重场景下游戏进度可能随帧率放慢。
- 0.4.108 增加希卡石视频所用的 [Y2R 颜色转换](bring-up.md#图形)，缺失服务的错误文件会记录服务名。
- 0.4.111 配合补齐解码入口的 [AQEW 重定位表](bring-up.md#aqew-重定位覆盖与风险)，808 已确认[希卡石视频](bring-up.md#希卡石视频)能正常播放。
- 0.4.112 移除视频专用探针、优先级切换和看门狗。新版 `oot3d.reloc`（410,444 字节）另补一个基类析构入口，
  仍可由 0.4.111 读取。两个版本均通过桌面 EKA2L1 希卡石影片和水之神殿 12、21 号房回归。
  **808 上 0.4.112 配新表在希卡石首帧前再次整机无响应，需强制重启。避免用该版播放。**
  [播放器忙等和进程优先级](bring-up.md#希卡石视频)是首要排查方向，真机阻塞点尚未确定。
- 0.4.113 仅恢复视频会话期间的进程降级。桌面 EKA2L1 连续两次进入希卡石、播放并退出，
  两次均在创建播放器线程前从 450 降至 350，退出选片菜单后回到 450。沿用 0.4.112 的全部游戏文件。
  用户已确认 808 上可正常播放。该版未恢复视频探针、GL 查错或看门狗。
- 0.4.114 移除触控摇杆的 3 像素模拟量死区。偏移 1 像素即有输出，48 像素达到满量程。
  HID 方向位阈值和视频会话优先级沿用 0.4.113。升级只需覆盖安装 SISX。
- 0.4.115 对 2D、2 的幂次 `kTexEtc1` 纹理启用 `GL_OES_compressed_ETC1_RGB8_texture`（`GL_ETC1_RGB8_OES`）原生透传
  （检测扩展与 `GL_COMPRESSED_TEXTURE_FORMATS`，不支持或非 2D/NPOT 时回退原 `RGB565` 软解）。更新时统一调用
  `glCompressedTexImage2D`（规范禁止 `glCompressedTexSubImage2D`），原地 Y 轴翻转时对 1.75% 的 `flip=1,diff=1,d=-4`
  块将反向差值截断为 `+3` 以避免 ETC2 模式冲突。桌面 EKA2L1 林克家回归确认 `etc1 1`、画面正常、无错误、存档未变，
  纹理缓存由 6,016.1 KiB（112 张）降至 3,171.5 KiB（113 张）；用户已确认 808 上运行正常。
  升级只需覆盖安装 SISX。
- 0.4.116 修复线程栈槽泄漏。旧版只分配不回收，每进一次希卡石影片都新建并退出一个线程，16 个槽除去常驻的 8 个，
  同一次运行里第 9 次进入会以 `no free stack slot` 中止。线程退出时还站在自己的槽上，所以改为下次创建线程时
  回收宿主线程已结束的槽（`ReapThreads`）。用户已确认 808 上运行正常。其余沿用 0.4.115，升级只需覆盖安装 SISX。
- 0.4.117 删除运行中的显存采样和 `perf.csv` 的 `gpu_used_kb`、`gpu_mine_kb` 两列。原来不管开不开日志，每 32 帧都调用一次
  `eglQueryProfilingDataNOK`；同一段代码在 SM3DL 的 808 记录里每次让渲染线程停约 35 ms。图形错误报告仍查一次。本作的帧率变化待真机测。

## 下一步

M5 发布收尾，按顺序：

1. **崩溃信息**（0.4.88）：每个线程装异常处理，CPU 故障时把线程名、异常类型、栈上的代码地址写进 `E:\oot3d\fatal.txt`，
   `tools/resolve_crash.py` 对照同次构建的 ELF 解析。先用它查清 `cpu_profile` 在真机上的崩溃。
2. **缓存策略**：跟踪长时间游玩时各缓存（程序、纹理、VBO/EBO、包围盒）的容量、预热命中率和显存峰值。
   0.4.90 和 0.4.95 各在真机玩到约 4 分钟（6296、6112 帧）时报了一次 1285。
   第二次是关掉游戏暂停界面时，全局显存只用了 63/128 MB，本进程 36.7 MB，其中缓存约 11 MB；错误发现于每 32 帧的例行检查，
   来源未定，怀疑是集中载入资源时的分配失败。0.4.97 起新纹理和渲染目标分配后立即查错，报告带版本号、最后一次分配和
   最近 24 次（每 32 帧）的显存与缓存走势，复现后再定缓存上限。
3. **正式打包流程**：发布用的构建和默认配置、版本号规则、安装说明（DEPLOY.md）、用户自备游戏数据生成导出文件的步骤。

运行时计算热点、验证数据和待测项见 [performance.md](performance.md#运行时热点与验证)。

## 里程碑

| 阶段 | 内容 | 状态 |
| --- | --- | --- |
| M0 | 工具链、EKA2L1 重定位陷阱、平台自检 | 完成 |
| M1 | 离线分析器：406 个补丁，34,202 项重定位 | 完成 |
| M2 | 加载器和最小 HLE，稳定提交帧 | 完成 |
| M3 | PICA200 → GLES2、触控、按键 | 完成。可变输入和细分几何着色器未实现，遇到会中止 |
| M4 | 音频、私有存档、三基址回归、808 试玩 | 完成 |
| 性能 | 808 复杂场景 30 FPS | 跟踪主线程长等待，排查首绘时的驱动阻塞 |
| M5 | 发布收尾：崩溃信息、缓存策略、正式打包 | 进行中 |

## 环境

全部在 Mac（arm64）上。`source scripts/env.sh` 设好路径，每项都可以用环境变量覆盖。

| 项 | 位置 |
| --- | --- |
| 游戏文件 | `~/Developer/oot3d-local/game/{code.bin,exheader.bin,romfs/,romfs.bin,title.json}` |
| 分析器输出 | `~/Developer/oot3d-local/generated/` |
| 真机日志、各版本归档 | `~/Developer/oot3d-local/m4-phone-1212/full04NN/`（下文称 `$PHONE`） |
| Python 环境 | `~/.venvs/oot3d`（`scripts/setup.sh` 创建） |
| Symbian SDK / CLI | `~/symbian-sdk`、`~/.venvs/symbian`（symbian-platform 0.3.3，clang/lld，直接产出 E32 和 SIS）。显示库用本机 `symbian-platform` 工作树重建过，加了 `CaptureKey`、`ReleaseCapturedKeys` 和 `kEndKeyClose`；`~/symbian-sdk/cmake/guest_volume_keys.*` 换成了带 `OpenVolumeKeyEventsL` 的版本。原版备份在 `~/symbian-sdk-backup-0.3.3-display`（`cmake/` 下是音量键的两个文件） |
| EKA2L1 源码和构建 | `~/Developer/Repo/EKA2L1`，构建在 `build/host` |
| 桌面模拟器数据 | `$EKA2L1_HOME`（`m4-phone-1212/desktop`），RM-807 固件，日志和 E 盘在其 `Library/Application Support/EKA2L1/` 下 |

浮点用 `SYMBIAN_TARGET_FPU=vfpv2`（softfp ABI），不要直接传 `-mfpu=vfp`。全部 C++ 用 `-O2`，热点文件加 `-marm`；
`main_symbian.cpp` 和 `gles2_backend.cpp` 要保持 Thumb，SDK 的图形 ABI 依赖它。

换一台机器时：装好 SDK 和 CLI，复制 `oot3d-local`（只能放在约定的两处位置），跑 `scripts/setup.sh`。

## 日常流程

```sh
source scripts/env.sh
pytest tests                                       # 工具、PICA、混音核心（含 ARMv6 黄金哈希）
(cd runtime && symbian app build --project .)      # 只构建
scripts/stage_drive.sh                             # 首次：把游戏数据放进模拟器 E 盘
scripts/emu.sh host                                # 启动桌面 EKA2L1（已在跑则跳过）
scripts/emu.sh smoke NAME                          # 安装、进存档 1 的树屋、截图、查错、核对存档
scripts/emu.sh                                     # 列出其余子命令：key、touch、shot、log、check…
tools/analyze_codebin.py --game local_assets/game --output local_assets/generated
tools/validate_shaders.py local_assets/shaders     # 严格校验导出的 GLSL ES 1.00
scripts/phone_build.sh OUT_DIR                     # 808 安装包，见“打包”
scripts/selftest.sh                                # 平台自检，用 symbian app run 连 iOS 模拟器版 EKA2L1（8765 端口）
```

要点：

- 桌面验证的是正确性：看截图、计数和错误行。桌面的帧率和线程耗时不能代表 808，GL 是模拟器 HLE。
  桌面 EKA2L1 的线程 CPU 时间有时整次运行都不前进。遇到 `*_cpu_pct` 为 -1 或 `cmd_cpu_us` 始终为 0 时重跑一次。
  它的 GLES 也不按 FBO 处理 `glViewport`，视口相关的实验只能在真机上看。
  Mac 锁屏或显示器休眠后，模拟器的 Swap 每帧阻塞 20 ms 以上，林克家从 30 FPS 掉到约 21 FPS；看桌面帧率前先确认没锁屏，`swap_us` 突然变大就是这个原因。
- 桌面按键：`5`/Enter 为 A，`1` B，`2` X，`3` Y，`4` L，`6` R，`0`/右软键 Start，`*`/`#` Select，方向键为摇杆，左软键和拨号键轮换屏幕布局。
- 从树屋走到户外平台：醒来后先按 `down` 离开床尾木桩，再按 `right` 走过工作台，对准双草叉和干草堆之间的亮门按 `up`，
  用 `5` 推进萨莉亚的对话。平台上每帧约 76–84 次绘制、3.1 万顶点。
- `emu.sh smoke` 会先备份存档到 `oot3d-local/runs/`，结束时比对。长期备份在 `$PHONE/desktop/save-backup-1214`。

## 重定位回归

改动分析器或加载器后，用三个基址验证没有漏修的指针：`dummy_pad_mb` 取 0、4、12 各跑一遍，每次重启模拟器，
CPU 后端用 dyncom（只有它的陷阱 PC 精确），并带上 `OOT3D_TRAP_ENABLE=1`，EKA2L1 需打上补丁 0001。
桌面还用 0007 记录实际后端，`config.yml` 设 `cpu: Dyncom` 并在日志过滤器保留 `System:info` 和
`Emulated.Stdout:trace`。每次从启动模拟器起独立收集完整日志，核对 `OOT3D_TRAP armed` 和实际加载地址。
`tools/check_m4_logs.py LOG0 LOG4 LOG12` 检查三份日志，`tools/merge_reloc_hits.py LOG` 汇总 `MISSED_RELOC`。
陷阱只给出旧地址和出错指令，不给出存放它的字，需要自己从指令往回找。补丁说明见
[eka2l1-patch/README.md](../eka2l1-patch/README.md)。
核对间接跳转可加用 [0008](../eka2l1-patch/README.md#0008-dyncom-edges)，沿用上述陷阱配置，
再设 `OOT3D_TRACE_EDGES=1` 并保留 `Memory:info`。默认关闭。现表的覆盖范围和已补齐的
基类虚表首槽见 [AQEW 重定位覆盖与风险](bring-up.md#aqew-重定位覆盖与风险)。

## 配置项

依次读 `E:\oot3d\config.ini`、`E:\Private\E56EBA06\config.ini` 和 C 盘的同名私有文件，后读的覆盖先读的。
每行 `key=value`，默认全部为 0。

| 键 | 作用 |
| --- | --- |
| `show_fps` | 1 显示帧率和帧时间，2 再加一行分项。这一项和下面两项都能在运行中从挂断键菜单切换 |
| `perf_log` | 写 `E:\oot3d\perf.csv` 和同目录的 `stalls.bin`。1 记录常规数据和慢调用，2 再加逐绘制计时。`show_fps=2` 时也会逐绘制计时 |
| `cpu_profile` | 从第 N 秒起以 1 ms 采样各线程的 PC，写 `profile.bin`；菜单打开时立即开始。0.4.84 真机上开始采样几秒后崩溃（0.4.79 正常），原因未查 |
| `cull_px` | 降画质：除了总会跳过的视口外绘制，再跳过投影后不到 N 个上屏像素（按 400×240 计）的绘制。默认 0；真机上 16 约 +0.5 FPS，远处小物件会消失 |
| `motion_scale` | 体感瞄准灵敏度，百分比，0 即 100 |
| `dummy_pad_mb` | 镜像前垫 N MB，用于重定位回归 |
| `trace_svc` | 打印前 N 个 SVC |
| `dump_shaders` | 导出生成的 GLSL 到 `E:\oot3d\shaders` |
| `dump_audio` | 录 N 秒混音结果到 `E:\oot3d\audio.raw`，会改变音频时序 |

0.4.105 起 `perf.csv` 每行约一秒，按 [字段名](../runtime/src/gpu/perf_format.h) 解析。旧版专用列已移除。各计时段可能嵌套。

- 0.4.107 起，`frames` 和 `fps` 按渲染线程实际合成的帧计，HUD 移除 `SKIP`，CSV 移除 `skipped_frames`。
  比较旧版画面帧率时，有该列的日志用 `frames - skipped_frames` 计算绘制帧数。分析脚本兼容两种格式。
  `draws` 只计实际绘制调用，`vb_gap3` 是间隔三个 VBlank 的帧数，`merged_presents` 是待处理呈现请求被更新的次数。
- `cmd_us` 是命令列表含完成通知的墙钟时间，`cmd_cpu_us` 是相应的渲染线程 CPU 时间。`wait_us` 是渲染线程等任务的时间。
  `swap_long` 统计 Swap 至少 5 ms 的次数。`fs_io_us` 仅计 RomFS 读调用，`dsp_mixes` 取已有混音计数在窗口两端的差。
- `compiles` 统计新程序键，`links` 只计游戏中实际新链接的程序。`compile_us` 含源码生成、编译、链接和初始化，
  其中 `link_us`、`link_status_us`、`reflect_us` 分别是链接、读链接状态和反射初始化。
  `prewarmed`、`prewarm_ms`、`warm_used` 分别是启动预热程序数、预热用时、累计用到的预热程序数。
- 两档都单独计首次绘制提交的 `first_draw_us`，在 `compile_us` 外。0.4.106 去掉了随后查错的 `first_check_us`。
  `draw_timing=1` 时 `prog_us` 至 `draw_us` 六列是逐绘制分项，`draw_us` 包含 `first_draw_us`。
  值为 0 时忽略这六列，包括切换 HUD 导致只测到部分绘制的窗口。
- `rows_93` 统计恰好 93 行的常量上传。`stall_log=1` 表示慢调用日志开启，`stall_lost` 为累计丢记录数。
  各版本计时和旧版探针的区别见[慢调用和线程唤醒](performance.md#慢调用和线程唤醒)。

## 剖析

从 0.4.104 起，第一次运行时进入要测的场景，正常从挂断键菜单选 `Quit game`，退出时写入 `E:\private\e56eba06\programs.bin`。
缓存只在本机使用，与存档分开。再次运行时自动预热，进入相同场景即可测命中效果。应用版本改变后重新学习。

排查间歇卡顿时，挂断键菜单打开 `Perf log`，保持 `CPU profile` 关闭，帧率显示选关或仅 FPS。卡顿恢复后继续玩几秒，
用菜单的 `Quit game` 确认退出，取同一次的 `E:\oot3d\perf.csv` 和 `E:\oot3d\stalls.bin`。
同一进程内关闭日志会写完尾部，再开会追加。下次启动后第一次开启会覆盖旧记录。
分析脚本自动找同目录 CSV，支持用 `--perf` 指定路径，时间范围以 `uptime_ms` 换算的秒数为准。

```sh
tools/stall_trace.py stalls.bin --min-ms 8
tools/cpu_profile.py profile.bin --elf oot3d.elf --from 40 --to 60
tests/dsp_arm_run.py     # 混音核心编成 ARMv6 在 Unicorn 上跑，count() 给出每帧指令数
```

剖析必须用同一次构建的 ELF，所以每个交付版本都要归档 `oot3d.elf`。线程阻塞时，采样会落在内核调用桩上，
不要当作 CPU 热点。桌面上需要 EKA2L1 补丁 0006 并设 `EKA2L1_THREAD_CONTEXT=1`。

## 打包

1. 递增 `runtime/symbian.toml` 的版本号。
2. `scripts/phone_build.sh "$PHONE/full04NNN"`（目录要新建，早期版本用过两位数的名字）：构建，把 E32 堆上限改成 128 MiB，加上三个设备兼容目标并复核。
   包不签名：可执行文件带 `SwEvent`，自签名证书本来就装不上。
3. 归档同次构建的 `runtime/.symbian/build/oot3d.elf`，把 SISX 复制到 `~/Downloads/OoT3D-0.4.NN/`。

用户在真机上覆盖安装即可，数据文件不变时不用重传。取日志前用挂断键菜单的 Quit game 退出游戏。
