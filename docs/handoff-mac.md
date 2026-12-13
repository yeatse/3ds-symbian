# 交接：开发迁到 Mac（2026-12-12）

## 2026-12-13 接手重点

**请用 `~/Downloads/OoT3D-0.4.16.sisx` 在 Nokia 808 上实测帧率、3D 特效与大场景切换性能**。前版 `0.4.15`（已提交 `50efeb2`）在真机上已可连续游玩一段时间且画面良好，但真机帧数偏低（大场景转换等 3D 效果更明显）且低帧时 CPU 仅 50–60%；`0.4.16`（UID `0xe56eba06`，覆盖安装）按 [D55](decisions.md) 消除稳态 `glGetError()` 同步阻塞、`BindFog` 重复重建、默认原生 `240×400` 上屏与隐藏下屏重绘、引入 `GlStateCache`、紧凑 16/8 位纹理与 LRU 淘汰、减少场景切换着色器编译并加入 RomFS 64 KiB 预读与全量 `-O2`/热路径 `-marm`，同时完整保留 `first_draw_post` + `AbortOnGlError` GL 保护与 D52/D54 顶点代码生成。模拟器 `dynarmic` 已跑通标题、选档、树屋至科奇里森林及下屏即时切换（74 对程序全部通过校验，标题与树屋帧率在纯软件 GL 受限的模拟器上仍从 11.97/11.90 FPS 升至 14.99/17.36 FPS）。M3 已通过，M4 仍待真机测速后安排人耳听感验收与 `dyncom` 三基址陷阱回归；M5 未开始。

### 先分清几个版本

| 对象 | 已知状态 |
| --- | --- |
| Downloads 中的 `OoT3D-0.4.16.sisx`，UID `0xe56eba06` | 最新完整版（`8144458b…` EXE / `b24da8b4…` SISX，128 MiB 堆）。D55 真机性能与场景切换优化，保留 D52 `SplitSkin`、D54 全路径特化与 D53 GL 保护；默认上屏 1× `240×400`（可在 `E:\oot3d\config.ini` 设 `aa_2x=1` 对比 `480×400`）。模拟器 `dynarmic` 已跑通开场至科奇里森林及下屏切换（74 程序零错误）。待 808 实测。 |
| Downloads 中的 `OoT3D-0.4.15.sisx`（旧版） | 808 实测可连续游玩一段时间且画面良好、无 `1285`/卡死，但低帧（尤以大场景切换/3D 为甚）时 CPU 仅 50–60%；已被 `0.4.16` 取代。 |
| Downloads 中 `OoTCheck40.sisx`，UID `0xe56eba08` | 独立开场探针，真机日志已归档至 `$PHONE/check40/phone.txt`。 |
| Downloads 中 `GPU-Draw2.sisx`，UID `0xe56eba09` | 独立绘制二分探针（0.6.0），真机日志已归档至 `$PHONE/draw2/phone.txt`。 |

### 当前证据

- **模拟器 `0.4.16` 实测（至科奇里森林 + 下屏切换）**：共 74 个程序（比 `0.4.15` 减少 4 个、`max_vs_bytes=5658`），`validate_shaders.py` 148/148 与 `glslangValidator -l` 74/74 全部通过；标题/树屋/森林实时帧率 14.99/17.36/15.97 FPS，音频 `underruns=0 overruns=0`，下屏切换即时生效，0 错误。
- **真机 `0.4.15` 连续游玩反馈**：已能持续游玩一段时间且画面效果良好；真机帧数偏低、大场景转换等 3D 效果尤为明显，低帧时 CPU 占 50–60%。
- **真机 `0.4.14` 确认 GL 保护有效，并定位剩余 `1285`**：`VideoCore IV HW` 上三骨骼 `SplitSkin` 程序全部通过（1,441 帧、69,973 Draw）；唯一新增触发点为未走特化与 `CleanBody()` 的 `path=1` 刚体程序 59（`9bf3771624460575`，`10546 B`、21 `if`、13 `picaMul`），`AbortOnGlError` 即刻落盘退出后系统正常。见 [D53](decisions.md) 与 [D54](decisions.md)。
- **真机 `draw2` 与硬件上限**：见 [D51](decisions.md)、[D52](decisions.md) 与 [BCM2763 实测](bcm2763.md)。

### 下一步在 Nokia 808 验证 0.4.16

1. 安装并运行 `~/Downloads/OoT3D-0.4.16.sisx`（覆盖同 UID `0xe56eba06`，数据仍在 `E:\oot3d\`），重点对比正常游玩、大场景切换（进出屋/森林）、3D 特效时的流畅度及左下屏切换开关是否正常；如需对比原 `480×400` 超采样与 `240×400` 清晰度/帧率，可在 `E:\oot3d\config.ini` 临时加一行 `aa_2x=1`。
2. 如流畅度达标且无异常，继续按 M4 门禁安排人耳听感验收与 `dyncom` 三基址陷阱回归；如仍有未知新程序触发 `AbortOnGlError`，把 `E:\oot3d\fatal.txt` 与 `fail_gl.*` 传回 `~/Downloads/`。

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
Mac 上进行：runtime 用本机的 symbian-platform 工具链构建，在 iOS 模拟器里的 EKA2L1（RM-807）上运行。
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
