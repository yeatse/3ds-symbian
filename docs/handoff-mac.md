# 交接：开发迁到 Mac（2026-12-12）

## 2026-12-13 接手重点

**当前源码已移除挂机键拦截，拨号键仍可切换主副屏。** 挂机键由系统处理，808 用户接受退后台。保留系统发出关闭请求时的退出流程。Downloads 的 `OoT3D-0.4.42.sisx` 是改动前的真机基线，未替换。下一次打包递增版本号。

### 性能排查优先级

`PHONE="$HOME/Developer/oot3d-local/m4-phone-1212"`。最近一次 808 采样在 `$PHONE/full0442/phone.csv`，166 列，可用同目录 check.py、report.py、split.py 分析。树屋 30.01、普通户外 28.01、高绘制量 27.31 FPS。目标为稳定 30 FPS。先看 [D83](decisions.md) 和 [实测记录](status.md)。

1. **分开计时呈现与 Swap。** 在 `runtime/src/gpu/gles2_backend.cpp` 的 TakePresent、Presenter::Draw、Swap 起止和首列表入队、执行处配对时间戳。772 帧普通户外的首列表均在前次 Swap 返回前入队。三周期帧比其他帧排队多 1.63 ms，其中 1.26 ms 与前次呈现重叠。按同一帧拆出取请求、合成、Swap 及返回后等待，避免重复计时。若合成占主导，分别测上下屏与 HUD、控件开销。若 Swap 占主导，先确认实际阻塞与线程 CPU，再评估提交顺序，保留帧缓冲依赖和完成中断语义。
2. **单列长停顿。** 93.353 秒后普通户外有 5 个第二列表长样本，平均墙钟 48.95 ms、线程 CPU 11.29 ms。记录焦点变化时间和长样本最慢的渲染阶段，拆开驱动调用、资源校验与完成回调。分别统计持续低帧和偶发卡顿，现有证据无法将尾段归因于切后台。
3. **核对第二次刷新前是否完成。** 普通户外 75 个三周期帧中 35 个已提交第五列表，仅 5 个已完成。将这三类按提交迟、已提交未完成、已完成分组，关联第二列表与呈现耗时。GSP 直接通知平均恢复 8 µs、重新拿锁 10 µs，先看长尾和间接等待，再决定是否调整调度。保留 60 Hz 刷新节拍。
4. **控制对照条件。** 同一路线重复采样，按绘制量、固定计算探针与计时开关分组。比较三周期占比、至少四周期次数、最慢连续区间和命令耗时。单次跨版 FPS 不足以证明收益。每轮只改一个变量，清理无收益实验。桌面使用本地编译的 Qt EKA2L1，真机验证驱动与调度。

[808 性能优化回顾与 24 版真机对照](performance-808.md)

### Mac 桌面复跑

本地 `~/Developer/Repo/EKA2L1` 的 `1fc998a29` 在已有 Release 构建目录应用 0004、0005 后执行 `ninja -C build/host -j6 eka2l1_qt`，已撤销两项源码补丁。直接复用构建产物。桌面测试目录保留 RM-807、Dynarmic、测试存档和采样配置。先查端口，已有实例时跳过启动。

```sh
w="$HOME/Developer/oot3d-local/m4-phone-1212/desktop"
api=http://127.0.0.1:18767/v1
curl -fsS "$api/devices" || (
  cd "$w" || exit 1
  env HOME="$w" CFFIXED_USER_HOME="$w" \
    "$HOME/Developer/Repo/EKA2L1/build/host/bin/EKA2L1.app/Contents/MacOS/EKA2L1" \
    --debug-control-port 18767 >host.log 2>&1 &
)
# Wait until /devices returns RM-807.
curl -fsSX POST "$api/apps/0xE56EBA06/launch"
```

用上述 API 直接控制。旧脚本和 SDK 默认仍指向 iOS 的 8765。日志在 `$w/Library/Application Support/EKA2L1/EKA2L1.log`，同目录 `data/drives/e/oot3d/perf.csv` 每次启动重写。先保存 CSV 再换版。标题用 rsk 跳过开场，再 rsk 进选档，lsk 切下屏，依次触摸 (255,320)、(160,318)，lsk 切回。树屋靠镜头方向走到墙边后左右微调，看到亮门时对准门再走。

### 先分清几个版本

| 对象 | 已知状态 |
| --- | --- |
| Downloads 中的 `OoT3D-0.4.37.sisx` | full0437/windows.py 按负载和计时模式分组，144–146 列为 EBO 上传、复用字节与固定运算 CPU 时间。index_cache=0 回退。 |
| Downloads 中的 `OoT3D-0.4.36.sisx` | full0436/windows.py 传入 CSV 路径分组，按 D75 排除 draw_timing=0 的分项耗时。perf_log=1 自动交替，2 固定全量。 |
| Downloads 中的 `OoT3D-0.4.35.sisx` | full0435。phone_compare.py 与 fairy.py 的 high 组分开看。run、low 为 perf (15) 专属时间段。新日志按 141–142 列与用户反馈定位动作。 |
| Downloads 中的 `OoT3D-0.4.34.sisx` | full0434。phone_compare.py 比较 137–138 列、空呈现、呈现排队与三周期帧。 |
| Downloads 中的 `OoT3D-0.4.33.sisx` | full0433。phone_compare.py 比较 124–136 列校验量、空呈现和资源使用中断。 |
| Downloads 中的 `OoT3D-0.4.32.sisx` | full0432。phone_compare.py 比较 124–132 列校验字节和峰值，按 D71 分析页变化与周期到期。 |
| Downloads 中的 `OoT3D-0.4.31.sisx` | full0431。phone_compare.py 室内含 57 个程序，户外沿用 D63，比较 124–128 列复查字节数和峰值，segments.py 分解第二列表各项耗时。 |
| Downloads 中的 `OoT3D-0.4.30.sisx` | full0430。phone_compare.py 按 D63 筛选，segments.py 再按累计程序数分组看 111–123 列。程序数用于分段，不作为场景唯一标识。 |
| Downloads 中的 `OoT3D-0.4.29.sisx` | full0429。phone_compare.py 按 D63 筛选。105–110 列按 gap3 和 other 各自 l2_cpu_n 计算完整第二列表墙钟和线程 CPU 均值。 |
| Downloads 中的 `OoT3D-0.4.28.sisx` | full0428。phone_compare.py 按 D63 筛选。新增 91–104 列，分别除以 gap3_prefix_n、other_prefix_n，比较首列表前、四个列表及其余间隙。 |
| Downloads 中的 `OoT3D-0.4.27.sisx` | full0427。phone_compare.py 按 D63 比较。gap3 和 other 两组按各自 n 计算末次提交、排队和执行回调耗时。 |
| Downloads 中的 `OoT3D-0.4.26.sisx` | full0426。phone_compare.py 按 D63 比较，关注 gap3_order、gap3_submit2、gap3_done2、gap3_transfer、gap3_transfer2。gpu_priority=1、index_cache=1 一起恢复旧设置。 |
| Downloads 中的 `OoT3D-0.4.25.sisx` | full0425。用 phone_compare.py 和 D63 条件比较。观察 list5_samples、list5_elapsed_us、list5_by_33ms、list5_gap3_by_33ms 和 attr_us。可用 index_cache=0 关闭索引缓存。 |
| Downloads 中的 `OoT3D-0.4.24.sisx` | full0424。phone_compare.py 重算匹配窗口。检查新增 vb_gap1/2/3/4plus、merged_presents、present_queue_us 与 cmd_us。 |
| Downloads 中的 `OoT3D-0.4.23.sisx` | full0423。每秒写一行，正常退出刷盘。对比 dsp_mix_us/dsp_mixes、dsp_cpu_pct、csv_write_us 和 5 列 after_list 等待。 |
| Downloads 中的 `OoT3D-0.4.22.sisx` | full0422。默认 cache_mode=1。若贴图或几何异常，在私有 config.ini 加 cache_mode=0 并重启。关注 vbo_check_bytes、tex_hash_bytes、cmd_us 和 wait_us。 |
| Downloads 中的 `OoT3D-0.4.21.sisx` | 构建目录 full0421b。默认启用顶点缓存，附加 4 列统计。若需同包对照或画面异常，在私有 config.ini 加 vertex_cache=0 并重启。 |
| Downloads 中的 `OoT3D-0.4.20.sisx` | 优化纹理、PICA 与 DSP，55 列 CSV 末尾增加 lut_us、hash_us（均包含于 tex_us）。 |
| Downloads 中的 `OoT3D-0.4.19.sisx` | 修复采样启动顺序，桌面四组开关启动通过。 |
| Downloads 中的 `OoT3D-0.4.18.sisx` | 开启采样时真机闪退，同 UID 和堆上限，保留 D56 采样，优化纹理与索引读取。 |
| Downloads 中的 `OoT3D-0.4.17.sisx`，UID `0xe56eba06` | 桌面基线（`535e8aa8…` EXE / `f880cebb…` SISX，128 MiB 堆）。D56 真机 HUD + CSV 定量分析版，支持 `E:\Private\E56EBA06\config.ini` 覆盖（`show_fps=1\|2`、`perf_log=1`）。保留 D55 全部优化与 D52/D54/D53 保护。模拟器 `dynarmic` 已通过 `show_fps=1`/`2`、`perf_log=0`/`1` 及树屋至户外平台实测（74 程序零错误）。待 808 实测采 `perf.csv`。 |
| Downloads 中的 `OoT3D-0.4.16.sisx`（前版） | 808 实测更流畅且流程完整，树屋内尚可、出门平台跑动仍偏慢且 CPU 达 90%+；已被 `0.4.17` 取代。 |
| Downloads 中 `OoTCheck40.sisx`，UID `0xe56eba08` | 独立开场探针，真机日志已归档至 `$PHONE/check40/phone.txt`。 |
| Downloads 中 `GPU-Draw2.sisx`，UID `0xe56eba09` | 独立绘制二分探针（0.6.0），真机日志已归档至 `$PHONE/draw2/phone.txt`。 |

### 当前证据

- **历史 iOS 模拟器 `0.4.17` 树屋 vs 户外门口平台对照（[D56](decisions.md)）**：
  - 树屋内稳态（`59` 程序、`33–40` draws/f、`12.6K` verts/f、`123.5 KB/f` 顶点、`21–24` 次 `FastHash` = `507–518 KB/f`、`tex_us=3.87–5.25 ms/f`）→ 走出到门口平台（`74` 程序、`75.1–129.0` draws/f、`30.6K–31.0K` verts/f、`407–415 KB/f` 顶点、**`45–47` 次 `FastHash` = `580–795 KB/f`（`8.82–14.30 MB/s`）**、`tex_us=5.75–7.17 ms/f`、`attr_us` 升 `2.8×–3.3×`）。
  - macOS `sample` 显示模拟器 `Graphics thread` 58.9%–64.1% 耗时在软件光栅 `GLRendererFloat`（真机无此项），但 `Symbian OS thread` 非等待活跃采样按每帧仍在户外增长 **+74%**、`dsp_cpu_pct` 从 `7.7%–9.4%` 升至 **`16.2%–18.3%`**；全流程 4 次运行 0 条错误。
- **真机 `0.4.16` 连续游玩反馈**：较 `0.4.15` 明显更流畅，游戏流程正常；树屋内尚可，出树屋在门口平台跑动仍明显慢且 CPU 占 90%+。
- **真机 `0.4.14` 确认 GL 保护有效，并定位剩余 `1285`**：`VideoCore IV HW` 上三骨骼 `SplitSkin` 程序全部通过（1,441 帧、69,973 Draw）；唯一新增触发点为 `program=59`（`9bf3771624460575`），`AbortOnGlError` 即刻落盘退出后系统正常。见 [D53](decisions.md) 与 [D54](decisions.md)。
- **真机 `draw2` 与硬件上限**：见 [D51](decisions.md)、[D52](decisions.md) 与 [BCM2763 实测](bcm2763.md)。

### 下轮 808 真机复测

沿用 `E:\Private\E56EBA06\config.ini` 中的 `show_fps=2` 和 `perf_log=1`。从存档 1 进入树屋，停留约 20 秒。出门后在木平台停留 40 秒，按 A 唤出精灵，再走动。记录切屏、退后台的时点。通过系统任务管理器正常关闭应用后，在下次启动前取回 `E:\oot3d\perf.csv`。挂机退后台不保证刷盘。遇到绘制错误另取 `fatal.txt` 和 `fail_gl.*`。

### 构建与历史回归

- `$PHONE/full0412` 是旧完整包的构建目录。新构建使用新版本号和独立输出目录，按 [部署说明](../DEPLOY.md) 用 `scripts/phone_build.sh` 打包，核验 128 MiB 堆上限及设备声明。复用原四个数据文件，完整包存档在 `E:\Private\E56EBA06\save\`。不要提交游戏数据、存档、截图和导出的着色器。
- SDK 已修复原构建目录切换 FPU 后残留旧 flags 的问题。用户允许在现有 symbian-platform checkout 修复。
  配置 `SYMBIAN_TARGET_FPU=vfpv2`，不要直接塞入 `-mfpu=vfp`。工具链源码与安装副本已同步。
  在 SDK 仓库执行 `~/.venvs/oot3d/bin/pytest -q symbian/tests/test_fpu_reconfigure.py symbian/tests/test_graphics_configuration.py`，30 项通过。
- 触控操作见 [README](../README.md)。已实测多点输入、切换下屏、森林移动、第一人称视角、装备、暂停和返回。
  用户确认偶发三角形来自 iOS 模拟器，暂不排查。下屏图标已按 D28 修复并在模拟器复验，历史修复包归档在 `$PHONE/d28`。光照与几何等扩展的范围见 D23。
- D24 三基址回归用的 VFPv2 EXE 的 SHA-256 为 `fadbf10b5fd199ed9c0e3227aa93a8478b3f3c4204e5a50bf2d44d0c89ccad95`。
  同一份带触控的 EXE 已完成 dyncom 三基址场景回归。d0、d4、d12 三份日志的末次回调计数分别为
  9216、5120、5120，均无欠载、溢出或补帧锁超时。三份日志共 97 个不同程序，582/582 份源码通过严格校验。
  用户允许从测试存档制作副本，跳过了部分剧情。第三槽从时光神殿出发，经过城邑和城门，最后在平原保存。
  使用 `$OUT/d-save` 中的副本重测，原始两槽及 system.dat 在 `$OUT/original-save/`，本轮已备份到 m4-phone-1212/original-save。
- 背景音乐与音效的听感仍待验收。保持用户系统音量设置。可在用户能试听时用 dynarmic 播放标题、
  选档、进树屋并移动，核对音乐连续性、按键和脚步音效有无明显爆音。试用版已加入混响、延迟、软削波和分档多相插值近似，见 D26。
  若需要排查，`dump_audio` 使用文件服务，关闭回调补帧，不能用其时序代表正常输出。
- 复测时记录 EXE SHA-256、CPU 后端、陷阱基址、日志和场景截图。每个 pad 都要彻底重启 EKA2L1，
  PATCH /v1/config 设 cpuBackend=dyncom、jitEnabled=false，再带环境变量启动。回到日常模式用
  cpuBackend=dynarmic、jitEnabled=true，不带陷阱环境变量重启。用 `tools/check_m4_logs.py LOG0 LOG4 LOG12`
  检查陷阱。用 `TMPDIR="$OUT/validation" tools/validate_shaders.py --log LOG DUMP_DIR` 验全部程序，多个日志重复传 --log。
- DevSound 在首次非静音样本到来后启动。每 64 次回调打点到 1024，此后每 1024 次一次。
  检查 underruns、overruns、priming、PlayError、device stalled 和 DSP 进度。Mac 为静音且音量为 0，
  未动系统设置。PCM 统计不能代替人耳验收。

`evoxt` 只有 2 核 2GB，构建 runtime 要好几分钟，EKA2L1 也跑得很慢，所以从这里开始开发改在用户的
Mac 上进行：runtime 用本机的 symbian-platform 工具链构建，在 本地 Qt 桌面版 EKA2L1（RM-807）上运行。
服务器上的环境原样保留，可以作为对照，但不再是主力环境。

用户确认过：Mac 是用户自己的机器，不算 AGENTS.md 里说的“别的机器”，游戏数据可以放在 Mac 上。
仍然不能进 git，不能拷到其他主机，不能发给外部服务。

## Mac 上的布局

| 路径 | 内容 |
| --- | --- |
| `~/Developer/Repo/oot3d-symbian` | 本仓库（`origin` 是 `https://github.com/yeatse/oot3d-symbian`，用 `gh` 登录的账号推送） |
| `~/Developer/oot3d-local/{game,generated,input}` | 从服务器 `/root/oot3d-local` 原样复制（权限 700）；仓库里的 `local_assets` 指向这里 |
| `~/Developer/oot3d-local/e-oot3d`、`oot3d.sis` | 迁移时的临时副本，可以忽略 |
| `~/symbian-sdk` | symbian-platform 0.3.3 macOS arm64 SDK（GitHub release `yeatse/symbian-platform` v0.3.3） |
| `~/.venvs/symbian` | symbian CLI 0.3.3（Python 3.11），`symbian/emulator/{attached,configuration,launch}.py` 已换成 `eka2l1-attached` 分支的版本 |
| `~/.symbian/config/emulator.json` | `{"control": "http://127.0.0.1:8765"}`：`symbian app run` 连接 iOS 模拟器里的 EKA2L1 |
| `~/.symbian/config/active-sdk.json` | 指向 `~/symbian-sdk/sdk.json` |
| `~/.venvs/oot3d` | 分析工具用的 Python 环境（`scripts/setup.sh` 创建） |
| `~/Developer/Repo/EKA2L1` | 用户的 EKA2L1 fork（`ios-next`），iOS 模拟器版就是从这里构建的 |
| `~/Developer/Repo/symbian-platform` | symbian-platform 源码（用户自己的 checkout，当前在 `sdl3-app-backend` 分支，D20 在此修复） |

`scripts/platform.sh` 按系统选择默认值（Linux 是服务器，macOS 是 Mac），其他脚本都通过它取路径。
Mac 上的值：`OOT3D_LOCAL=~/Developer/oot3d-local`、`EKA2L1_CONTROL=http://127.0.0.1:8765`，
模拟器数据目录是 `$(xcrun simctl get_app_container booted com.eka2l1.emulator data)/Documents/data`，
日志在它下面的 `EKA2L1.log`。重装 app 后容器路径可能会变，所以每次都要通过 `simctl` 解析，不要写死。

## iOS 模拟器里的 EKA2L1

- 模拟器：iPhone 16 Pro（iOS 27.2，UDID `26D5FEDA-3BDC-4699-83ED-58B749D676DF`），已启动。
- App：从 `~/Developer/Repo/EKA2L1` 的 `1fc998a29`（ios-next）构建的 **Release** 版，构建时临时打上了
  `0001`（环境变量控制的陷阱）、`eka2l1-patch/0004-kernel-condvar-mutex-handover.patch` 和 `0005-gles-mirrored-repeat.patch`。构建装好以后，
  这三个补丁已经从 EKA2L1 工作树撤掉了；那个仓库还有用户自己没提交的改动（`AGENTS.md`、`docs/ios-asphalt6-x7.md`），
  不要动它们。
- 当前设备 RM-807（808 PureView，设备序号 17），日常 CPU 后端为 `dynarmic`。
  runtime 装在 `E:\sys\bin\oot3d.exe`（UID `0xE56EBA06`）。
- 控制 API：`http://127.0.0.1:8765/v1`，接口说明见 EKA2L1 源码 `src/emu/ios/App/DebugControlServer.swift`
  开头的文档注释。和服务器 Qt 前端的 8767 是同一套 API（`/v1/session`、`/v1/input/key`、`/v1/screenshot`、
  `/v1/log`、`/v1/wait` 等）。
- 要重新构建 EKA2L1 时（比如 PR #1103 合入后不再需要 0005）：

  ```sh
  cd ~/Developer/Repo/EKA2L1
  git apply ~/Developer/Repo/oot3d-symbian/eka2l1-patch/0001-*.patch \
            ~/Developer/Repo/oot3d-symbian/eka2l1-patch/0004-kernel-condvar-mutex-handover.patch \
            ~/Developer/Repo/oot3d-symbian/eka2l1-patch/0005-gles-mirrored-repeat.patch
  EKA2L1_IOS_CONFIGURATION=Release ./scripts/build_ios.sh simulator
  xcrun simctl install booted build/ios-simulator/src/emu/ios/Release-iphonesimulator/EKA2L1.app
  git apply -R ...   # 用同样的补丁列表撤回，EKA2L1 仓库里不提交这些补丁
  xcrun simctl launch booted com.eka2l1.emulator
  curl -s -X POST 127.0.0.1:8765/v1/devices/rm-807/boot
  ```

  补丁 0001 已通过 iOS 自检，0003（gdbstub）未验证。陷阱的 PC
  只在 dyncom 里精确；在模拟器上要给 app 传环境变量，用 `SIMCTL_CHILD_OOT3D_TRAP_ENABLE=1 xcrun simctl launch …`。
  M4 门禁的陷阱回归需要这套组合，第一次用时先跑 `scripts/selftest.sh --expect-trap` 确认陷阱真的生效。

## 日常流程（Mac）

```sh
cd ~/Developer/Repo/oot3d-symbian
source scripts/env.sh
export OOT3D_CTL_DIR="$OOT3D_LOCAL/drive"
sh scripts/setup.sh                 # 可重复执行；生成 runtime/sdk-location.json、local_assets 链接、分析环境
sh scripts/stage_drive.sh           # 把 code.bin、oot3d.reloc/patch 放进模拟器 E:\oot3d，romfs.bin 用软链接
(cd runtime && symbian app build --project .)   # 完整构建约 40 秒
scripts/run_runtime.sh 60           # 构建 + 打 SIS + 安装 + 启动，60 秒后关掉，打印 OOT3D 日志
scripts/runtime_ctl.sh start        # 后台运行；之后 key/touch/shot/log/stop
sh scripts/drive_kokiri.sh 60       # 从标题画面推进到存档 1 的树屋，截图在 $OOT3D_CTL_DIR/kokiri.png
pytest tests                        # 含 DSP 混音核心的主机单元测试（需要 c++）
```

- `runtime_ctl.sh` 默认把证据存入 `$OOT3D_LOCAL/drive`。iOS 多点输入使用截图原始坐标。
  在 360×640 窗口、上屏显示且控件可见时，用两个不同 ID 验证摇杆与 L 的同时按压和释放。

  ```sh
  ctl=scripts/runtime_ctl.sh
  $ctl pointer down 0 102 94
  $ctl pointer move 0 106 38
  $ctl pointer down 1 315 42
  sleep 2
  $ctl shot joint
  $ctl pointer up 0 106 38
  $ctl pointer up 1 315 42
  sleep 2
  $ctl shot release
  ```

- 只换 runtime、不重新打包也可以：构建后把 `runtime/.symbian/build/oot3d.exe` 直接拷到模拟器数据目录的
  `drives/e/sys/bin/oot3d.exe`（先 `curl -X DELETE …/v1/session` 关掉正在运行的会话）。
- `E:\oot3d\config.ini` 的键：`dummy_pad_mb`、`trace_svc`、`dump_shaders`、`dump_audio`（秒数，把最终混音写到
  `E:\oot3d\audio.raw`，s16 立体声 32728 Hz）。文件上限 256 字节。
- 存档在 `E:\Private\E56EBA06\save\`。测试前先备份，测试后逐文件比对。启动脚本不创建该目录。
- **CPU 后端用 dynarmic。** 模拟器已经切到 dynarmic JIT（`PATCH /v1/config {"jitEnabled":true}` 后重启 app，
  日志里会出现 `iOS CPU backend: dynarmic (JIT opt-in: true, JIT permission: true)`）。实测游戏约 23.5 帧/秒，
  VBlank 约 55 次/秒，该历史数据不能外推到 808 真机。`ekalynx` 解释器约 1200 个 VBlank 才出 245 帧，太慢。
  陷阱回归仍然要 dyncom（PC 精确），到时再切。
- `drive_kokiri.sh` 的按键节奏是按服务器的速度写死的，在 dynarmic 下对不上（跑完停在标题演示过场里，存档没动）。
  需要改成按画面状态推进，或者重新调等待时间。
- 模拟器的声音从 Mac 扬声器出来。音质要靠人耳判断时，请用户听。
- 截图可以在本地看。游戏资源（贴图、音频、反汇编）只在本机做数值分析，不要大段贴进文档或日志。
- `glslangValidator`：Mac 上用 `brew install glslang` 安装（`validate_shaders.py` 需要）。
  `gdb-multiarch` 在 Mac 上没有，需要 GDB 时用服务器。

## 注意事项

- 以前在服务器上踩过的坑（日志丢行、等 20 秒再看截图、`OOT3D_LINES` 先截断再过滤）在 Mac 上一样存在；
  按键是否生效以截图为准。控制 API 的 `/v1/wait {"until":"log","pattern":…}` 可以用来等某条日志出现。
- 不要在 `~/Developer/Repo/symbian-platform` 目录里跑 `python -c 'import symbian'`：当前目录会排在 site-packages
  前面，导入到的是源码 checkout，不是装好的 CLI。
- macOS 自带的是 BSD sed，不支持 `\|`，要用 `sed -E`。
- PR EKA2L1#1103（`GL_MIRRORED_REPEAT`）合入后：把 fork 的 master 同步进 ios-next，删掉补丁 0005，
  并更新 `eka2l1-patch/README.md`。
- 服务器 `evoxt` 上的 `/root/kokiri.sh` 已经由 `scripts/drive_kokiri.sh` 取代。服务器的 `config.ini` 现在是
  `dump_shaders=1`、`dump_audio=0`。
