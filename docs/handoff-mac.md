# 交接：开发迁到 Mac（2026-12-12）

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
| `~/Developer/Repo/symbian-platform` | symbian-platform 源码（用户自己的 checkout，当前在 `sdl3-app-backend` 分支，不要改它） |

`scripts/platform.sh` 按系统选择默认值（Linux 是服务器，macOS 是 Mac），其他脚本都通过它取路径。
Mac 上的值：`OOT3D_LOCAL=~/Developer/oot3d-local`、`EKA2L1_CONTROL=http://127.0.0.1:8765`，
模拟器数据目录是 `$(xcrun simctl get_app_container booted com.eka2l1.emulator data)/Documents/data`，
日志在它下面的 `EKA2L1.log`。重装 app 后容器路径可能会变，所以每次都要通过 `simctl` 解析，不要写死。

## iOS 模拟器里的 EKA2L1

- 模拟器：iPhone 16 Pro（iOS 27.2，UDID `26D5FEDA-3BDC-4699-83ED-58B749D676DF`），已启动。
- App：从 `~/Developer/Repo/EKA2L1` 的 `1fc998a29`（ios-next）构建的 **Release** 版，构建时临时打上了
  `eka2l1-patch/0004-kernel-condvar-mutex-handover.patch` 和 `0005-gles-mirrored-repeat.patch`。构建装好以后，
  这两个补丁已经从 EKA2L1 工作树撤掉了；那个仓库还有用户自己没提交的改动（`AGENTS.md`、`docs/ios-asphalt6-x7.md`），
  不要动它们。
- 当前设备 RM-807（808 PureView，设备序号 17），CPU 后端 `ekalynx`（模拟器默认值，`config.yml` 里的 `cpu:`）。
  runtime 装在 `E:\sys\bin\oot3d.exe`（UID `0xE56EBA06`）。
- 控制 API：`http://127.0.0.1:8765/v1`，接口说明见 EKA2L1 源码 `src/emu/ios/App/DebugControlServer.swift`
  开头的文档注释。和服务器 Qt 前端的 8767 是同一套 API（`/v1/session`、`/v1/input/key`、`/v1/screenshot`、
  `/v1/log`、`/v1/wait` 等）。
- 要重新构建 EKA2L1 时（比如需要陷阱补丁 0001，或者 PR #1103 合入后不再需要 0005）：

  ```sh
  cd ~/Developer/Repo/EKA2L1
  git apply ~/Developer/Repo/oot3d-symbian/eka2l1-patch/0004-kernel-condvar-mutex-handover.patch \
            ~/Developer/Repo/oot3d-symbian/eka2l1-patch/0005-gles-mirrored-repeat.patch
  EKA2L1_IOS_CONFIGURATION=Release ./scripts/build_ios.sh simulator
  xcrun simctl install booted build/ios-simulator/src/emu/ios/Release-iphonesimulator/EKA2L1.app
  git apply -R ...   # 用同样的补丁列表撤回，EKA2L1 仓库里不提交这些补丁
  xcrun simctl launch booted com.eka2l1.emulator
  curl -s -X POST 127.0.0.1:8765/v1/devices/rm-807/boot
  ```

  补丁 0001（陷阱）和 0003（gdbstub）在当前 ios-next 上也能干净应用，但还没在 iOS 上验证过。陷阱的 PC
  只在 dyncom 里精确；在模拟器上要给 app 传环境变量，用 `SIMCTL_CHILD_OOT3D_TRAP_ENABLE=1 xcrun simctl launch …`。
  M4 门禁的陷阱回归需要这套组合，第一次用时先跑 `scripts/selftest.sh --expect-trap` 确认陷阱真的生效。

## 日常流程（Mac）

```sh
cd ~/Developer/Repo/oot3d-symbian
source scripts/env.sh
sh scripts/setup.sh                 # 可重复执行；生成 runtime/sdk-location.json、local_assets 链接、分析环境
sh scripts/stage_drive.sh           # 把 code.bin、oot3d.reloc/patch 放进模拟器 E:\oot3d，romfs.bin 用软链接
(cd runtime && symbian app build --project .)   # 完整构建约 40 秒
scripts/run_runtime.sh 60           # 构建 + 打 SIS + 安装 + 启动，60 秒后关掉，打印 OOT3D 日志
scripts/runtime_ctl.sh start        # 后台运行；之后 key/touch/shot/log/stop
sh scripts/drive_kokiri.sh 60       # 从标题画面推进到存档 1 的树屋，截图在 /tmp/drive/kokiri.png
pytest tests                        # 含 DSP 混音核心的主机单元测试（需要 c++）
```

- 只换 runtime、不重新打包也可以：构建后把 `runtime/.symbian/build/oot3d.exe` 直接拷到模拟器数据目录的
  `drives/e/sys/bin/oot3d.exe`（先 `curl -X DELETE …/v1/session` 关掉正在运行的会话）。
- `E:\oot3d\config.ini` 的键：`dummy_pad_mb`、`trace_svc`、`dump_shaders`、`dump_audio`（秒数，把最终混音写到
  `E:\oot3d\audio.raw`，s16 立体声 32728 Hz）。文件上限 256 字节。
- 存档在 `E:\oot3d\save\`（已从服务器带过来，存档 1 在 Link 的树屋里）。
- **CPU 后端用 dynarmic。** 模拟器已经切到 dynarmic JIT（`PATCH /v1/config {"jitEnabled":true}` 后重启 app，
  日志里会出现 `iOS CPU backend: dynarmic (JIT opt-in: true, JIT permission: true)`）。实测游戏约 23.5 帧/秒，
  VBlank 约 55 次/秒，接近实机速度。`ekalynx` 解释器约 1200 个 VBlank 才出 245 帧，太慢。
  陷阱回归仍然要 dyncom（PC 精确），到时再切。
- `drive_kokiri.sh` 的按键节奏是按服务器的速度写死的，在 dynarmic 下对不上（跑完停在标题演示过场里，存档没动）。
  需要改成按画面状态推进，或者重新调等待时间。
- 模拟器的声音从 Mac 扬声器出来。音质要靠人耳判断时，请用户听。
- 截图可以在本地看。游戏资源（贴图、音频、反汇编）只在本机做数值分析，不要大段贴进文档或日志。
- `glslangValidator`：Mac 上用 `brew install glslang` 安装（`validate_shaders.py` 需要）。
  `gdb-multiarch` 在 Mac 上没有，需要 GDB 时用服务器。

## 进度

M0–M2 已完成。M3 只剩“随场景补渲染特性”（片元光照 LUT、气体雾、几何着色器、立方体贴图）和着色器收集，
见 `docs/status.md`。M4 已经开工，最新提交是 `08e6bf5`：

- **已完成**：`runtime/src/audio/dsp_core.{h,cpp}`（与平台无关的 DSP 音频帧：24 路声源、队列与内嵌缓冲区、
  PCM8/PCM16/ADPCM、线性插值、简单和双二阶滤波、三路四声道混音、aux 总线、主音量和饱和）；
  `audio_out.{h,cpp}`（DevSound 线程、无锁环形缓冲区、32728→32000 Hz 带水位调节的重采样）；
  `srv_dsp.cpp` 的帧线程；`dump_audio`；`tests/dsp_core_test.cpp`。
- **修掉的老缺陷**：`ConvertProcessAddressFromDspDram` 先把 `cmd[1]` 改成结果码再计算地址，所有结构都落在
  DSP RAM 起点，混音器什么都读不到。修好后标题画面起就有声音：rms 1000–5000，帧边界（每 160 样本）
  和其他位置的二阶差分均值是 172 和 169，没有边界爆音。
- **没解决：实时输出欠载。** 转储（生产端）是连续的，但 DevSound 一直报欠载。已经查到的：
  - 帧线程的 `AfterHighRes(4889)` 本身很准（实测每次约 5.3ms）。时间都花在等 runtime 的全局锁上：
    客体线程持锁时间很长，47 秒里有 25 秒在等锁，单次最长 1.18 秒。Mac 和服务器上的表现一样，
    所以不是服务器太慢造成的。
  - 已经改成：混音只拿 DSP 自己的 `mixer_lock_`，每次唤醒只拿一次全局锁去发中断；补帧上限 64 帧。
    改完后欠载从约 900/1024 降到 226/1024 个缓冲区。
  - 环形缓冲区的目标水位改成“一个设备缓冲区 + 4096 帧”，环形缓冲区 1 秒（EKA2L1 的 DevSound 缓冲区是
    4096 帧）。Mac + dynarmic 实测：前 1024 个缓冲区欠载 68、溢出 13（启动阶段），下一个 1024 个只欠载 9、
    溢出 0。水位从 10523 涨到 14176 帧（约 0.43 秒延迟），说明设备消耗比 DSP 生产略慢，重采样调节还没收敛；
    音效延迟偏大，可以考虑加大调节幅度或降低目标。ekalynx 下 DevSound 回调非常稀疏，那是模拟器整体太慢。
  - 把 DSP 线程和输出线程提到 `EPriorityMuchMore` 没有帮助（游戏 0x18/0x1a 优先级的线程映射成
    `EPriorityMore`）。
  - 游戏每帧不会调 DSP 的 IPC，所以不能在 IPC 里同步补帧。
  - 还要考虑的方向：一次补多帧时，游戏音频线程每次唤醒只处理一帧（事件会合并），流式 BGM 可能会被提前耗尽；
    看客体持锁那么久的原因（GPU 线程？），缩小全局锁的范围；最终以 808 真机为准，EKA2L1 的调度特性
    不一定能代表真机。
- **M4 剩余**：
  1. 音质：没有明显爆音、没有欠载（需要用户在 Mac 上听）。
  2. 存档：重启模拟器后能读档。服务器上已经观察到重启会话后文件选择页能显示存档，还缺完整的证据。
  3. 全流程回归：标题动画、科奇里森林、德库树内部、海拉鲁平原、暂停菜单、切换道具、存档读档；在 3 个
     `dummy_pad_mb` 下都要 0 个 `MISSED_RELOC`，也没有因为未实现的 SVC/IPC 而崩溃（需要陷阱补丁 0001 + dyncom）。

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
