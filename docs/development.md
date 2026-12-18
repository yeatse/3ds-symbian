# 开发主线

## 现状（2026-12-18）

- 游戏在 808 上可以从标题一路玩下去：图像、触控、声音、存档都正常，声音质量用户已认可。
- 帧率（0.4.79–0.4.86 真机）：树屋和户外平台 30，村内约 27.6，水之神殿入口游泳约 27.4（视口外剔除后）。
- 0.4.87 结束绘制剔除，性能主线暂停，开始 M5。

## 下一步

M5 发布收尾，按顺序：

1. **崩溃信息**（0.4.88）：每个线程装异常处理，CPU 故障时把线程名、异常类型、栈上的代码地址写进 `E:\oot3d\fatal.txt`，
   `tools/resolve_crash.py` 对照同次构建的 ELF 解析。先用它查清 `cpu_profile` 在真机上的崩溃。
2. **缓存策略**：长时间游玩时各缓存（程序、纹理、VBO/EBO、包围盒）的上限和淘汰是否都有界；首次编译着色器的停顿
   能否靠记录用过的程序、下次启动时预编译来消除。0.4.90 和 0.4.95 各在真机玩到约 4 分钟（6296、6112 帧）时报了一次 1285。
   第二次是关掉游戏暂停界面时，全局显存只用了 63/128 MB，本进程 36.7 MB，其中缓存约 11 MB；错误发现于每 32 帧的例行检查，
   来源未定，怀疑是集中载入资源时的分配失败。0.4.97 起新纹理和渲染目标分配后立即查错，报告带版本号、最后一次分配和
   最近 24 次（每 32 帧）的显存与缓存走势，复现后再定缓存上限。
3. **正式打包流程**：发布用的构建和默认配置、版本号规则、安装说明（DEPLOY.md）、用户自备游戏数据生成导出文件的步骤。

性能剩余方向见 [performance.md](performance.md#剩余方向)。

## 里程碑

| 阶段 | 内容 | 状态 |
| --- | --- | --- |
| M0 | 工具链、EKA2L1 重定位陷阱、平台自检 | 完成 |
| M1 | 离线分析器：406 个补丁，34,442 项重定位 | 完成 |
| M2 | 加载器和最小 HLE，稳定提交帧 | 完成 |
| M3 | PICA200 → GLES2、触控、按键 | 完成。可变输入和细分几何着色器未实现，遇到会中止 |
| M4 | 音频、私有存档、三基址回归、808 试玩 | 完成 |
| 性能 | 808 复杂场景 30 FPS | 暂停：村内、水神殿约 27.5 |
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
  桌面 EKA2L1 的线程 CPU 时间有时整次运行都不前进，CSV 里 `*_cpu_pct`、`probe_cpu_us` 会是 -1，`cmd_cpu_us` 为 0；重跑一次即可。
  它的 GLES 也不按 FBO 处理 `glViewport`，视口相关的实验只能在真机上看。
  Mac 锁屏或显示器休眠后，模拟器的 Swap 每帧阻塞 20 ms 以上，林克家从 30 FPS 掉到约 21 FPS；看桌面帧率前先确认没锁屏，`swap_us` 突然变大就是这个原因。
- 桌面按键：`5`/Enter 为 A，`1` B，`2` X，`3` Y，`4` L，`6` R，`0`/右软键 Start，`*`/`#` Select，方向键为摇杆，左软键和拨号键轮换屏幕布局。
- 从树屋走到户外平台：醒来后先按 `down` 离开床尾木桩，再按 `right` 走过工作台，对准双草叉和干草堆之间的亮门按 `up`，
  用 `5` 推进萨莉亚的对话。平台上每帧约 76–84 次绘制、3.1 万顶点。
- `emu.sh smoke` 会先备份存档到 `oot3d-local/runs/`，结束时比对。长期备份在 `$PHONE/desktop/save-backup-1214`。

## 重定位回归

改动分析器或加载器后，用三个基址验证没有漏修的指针：`dummy_pad_mb` 取 0、4、12 各跑一遍，每次重启模拟器，
CPU 后端用 dyncom（只有它的陷阱 PC 精确），并带上 `OOT3D_TRAP_ENABLE=1`，EKA2L1 需打上补丁 0001。
`tools/check_m4_logs.py LOG0 LOG4 LOG12` 检查三份日志，`tools/merge_reloc_hits.py LOG` 汇总 `MISSED_RELOC`。
陷阱只给出旧地址和出错指令，不给出存放它的字，需要自己从指令往回找。补丁说明见
[eka2l1-patch/README.md](../eka2l1-patch/README.md)。

## 配置项

依次读 `E:\oot3d\config.ini`、`E:\Private\E56EBA06\config.ini` 和 C 盘的同名私有文件，后读的覆盖先读的。
每行 `key=value`，默认全部为 0。

| 键 | 作用 |
| --- | --- |
| `show_fps` | 1 显示帧率和帧时间，2 再加一行分项。这一项和下面两项都能在运行中从挂断键菜单切换 |
| `perf_log` | 写 `E:\oot3d\perf.csv`。1 按窗口 1001 交替逐绘制计时，2 始终计时 |
| `cpu_profile` | 从第 N 秒起以 1 ms 采样各线程的 PC，写 `profile.bin`；菜单打开时立即开始。0.4.84 真机上开始采样几秒后崩溃（0.4.79 正常），原因未查 |
| `cull_px` | 降画质：除了总会跳过的视口外绘制，再跳过投影后不到 N 个上屏像素（按 400×240 计）的绘制。默认 0；真机上 16 约 +0.5 FPS，远处小物件会消失 |
| `motion_scale` | 体感瞄准灵敏度，百分比，0 即 100 |
| `dummy_pad_mb` | 镜像前垫 N MB，用于重定位回归 |
| `trace_svc` | 打印前 N 个 SVC |
| `dump_shaders` | 导出生成的 GLSL 到 `E:\oot3d\shaders` |
| `dump_audio` | 录 N 秒混音结果到 `E:\oot3d\audio.raw`，会改变音频时序 |

`perf.csv` 每行约一秒，列由 `runtime/src/gpu/perf_format.h` 里的一张表生成。`*_us` 是墙钟时间，含调度和等待；
`tex_us` 包含 `lut_us` 和 `hash_us`。`cmd_cpu_us` 是处理命令列表时渲染线程实际用掉的 CPU，`swap_long` 是 Swap 阻塞超过 5 ms 的次数。`draw_cpu_us`、`uniform_cpu_us` 是 GL 绘制调用和常量上传期间渲染线程的 CPU 时间，和 `draw_us`、`uniform_us` 的墙钟对比，差值是卡在驱动或被抢占的时间；`uniform_calls`、`uniform_bytes` 是每个窗口的 `glUniform*` 调用次数和字节数（不含采样器绑定），`bone_rows` 是上传的骨骼位置矩阵行数。`draw_cpu_zero` 统计 CPU 时间没前进的绘制调用，数值很大说明时钟精度不够。`draw_timing=0` 的行里 `prog_us` 到 `draw_us` 没有测量，不能计入均值。
`culled_outside`、`culled_small` 是跳过的绘制次数，`cull_px` 列是当时的阈值，`cull_untested` 是无法判断（位置不是单一输入的仿射链、蒙皮等）的次数，`cull_cpu_us` 是判断本身的渲染线程 CPU 时间（含约一次读时钟的开销，约 1 µs/次）。`draws` 只计真正提交的绘制。
`frames` 和 `fps` 是游戏帧（呈现请求），含自动跳过没画的帧，`skipped_frames` 是其中没画的，`skipped_draws` 是因此或因下屏隐藏而跳过的绘制；HUD 上的 `SKIP:N` 是每秒跳过的帧数。按帧平均的列也按游戏帧算。`vb_gap3` 是跨了三个 VBlank 的帧数。`probe_cpu_us` 是一段固定运算的 CPU 时间，变大说明 CPU 变慢。
0.4.67 及以前的 CSV 是 199 列的旧格式，分析脚本和各自版本一起归档在 `$PHONE/full04NN/`。

## 剖析

```sh
tools/cpu_profile.py profile.bin --elf oot3d.elf --from 40 --to 60
tests/dsp_arm_run.py     # 混音核心编成 ARMv6 在 Unicorn 上跑，count() 给出每帧指令数
```

剖析必须用同一次构建的 ELF，所以每个交付版本都要归档 `oot3d.elf`。线程阻塞时，采样会落在内核调用桩上，
不要当作 CPU 热点。桌面上需要 EKA2L1 补丁 0006 并设 `EKA2L1_THREAD_CONTEXT=1`。

## 打包

1. 递增 `runtime/symbian.toml` 的版本号。
2. `scripts/phone_build.sh "$PHONE/full04NN"`：构建，把 E32 堆上限改成 128 MiB，加上三个设备兼容目标并复核。
   包不签名：可执行文件带 `SwEvent`，自签名证书本来就装不上。
3. 归档同次构建的 `runtime/.symbian/build/oot3d.elf`，把 SISX 复制到 `~/Downloads/OoT3D-0.4.NN/`。

用户在真机上覆盖安装即可，数据文件不变时不用重传。取日志前用挂断键菜单的 Quit game 退出游戏。
