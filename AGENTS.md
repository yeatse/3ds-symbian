# AGENTS.md — OoT3D-Symbian

把《塞尔达传说：时之笛 3D》（3DS）按 Route B（ARMv6K 代码原位重定位 + 等长指令补丁 +
Symbian HLE 运行时）移植成 Nokia 808 PureView（Symbian Belle FP2）上原生运行的 SIS 包。
2026-12-12 起开发改在用户的 Mac 上：runtime 用本机 symbian-platform 工具链构建，在 iOS 模拟器里的 EKA2L1
（RM-807 固件）上运行。服务器 `evoxt` 的环境保留作对照。**先读 `docs/handoff-mac.md`**，下面的服务器路径
在 Mac 上对应的位置也在那里。

## 先读什么

按优先级：

0. `docs/handoff-mac.md`：Mac 环境、当前进度和 M4 的未决问题。
1. `docs/decisions.md`：对规格的修订和已定决策，**与 SPEC 冲突时以它为准**。
2. `SPEC.md`：原始规格（用户提供，原样保存，不要改写）。里程碑和验收门禁以它为准。
3. `docs/status.md`：当前进度、下一步任务和证据记录。每次开工先读，收工前更新。
4. `docs/risks.md`：对规格做技术审查时发现的风险和待验证假设。动手实现相关模块前先读对应条目。
5. `docs/environment.md`：服务器路径、工具和常用命令。
6. `docs/title-aqew.md`：目标版本的二进制事实（布局、哈希、指令普查）。
7. `docs/migration.md`：换服务器时看。

## 硬性规则

- SPEC §0 的六条工程铁律全部有效：等长原位补丁、不依赖内核保存 TPIDRURW、进入客体代码前做
  `User::IMB_Range`、着色器严格 GLSL ES 1.00、版权隔离、bring-up 期间禁止静默吞错。
- **版权隔离**：游戏原始文件和由它导出的产物只存放在 `/root/oot3d-local/`（服务器）和
  `~/Developer/oot3d-local/`（用户的 Mac），权限 700，仓库里的 `local_assets` 只是指向它的软链接，
  已被 gitignore。禁止把游戏数据提交进 git、拷到这两处以外的机器或发给任何外部服务，也不要在日志或文档里大段贴出反汇编原文和资源内容。
  地址、大小、计数、哈希这类脱敏元数据可以入库。
- 只针对 `docs/title-aqew.md` 记录的这一个版本（`CTR-P-AQEW`）。社区资料（zeldaret、Randomizer
  等）都基于美版或欧版，只能拿来对照理解，不能直接套用其中的偏移。
- 按 M0 → M5 的顺序推进。上一阶段的验收门禁没有拿到证据之前，不进入下一阶段。
  证据（命令、日志片段、截图路径、计数）写进 `docs/status.md`。
- 遇到未实现的 SVC、IPC 命令或格式，打印完整现场后中止。工具脚本里没实现的阶段要
  `raise NotImplementedError`，不能输出空表冒充成功。
- 改动 EKA2L1 时只能改 `/root/EKA2L1` 或 Mac 上 `~/Developer/Repo/EKA2L1` 的工作树（不提交），改动必须由环境变量开关控制、默认关闭，并把补丁导出到
  `eka2l1-patch/`。这些补丁是诊断工具，不往上游提交。规则见 `eka2l1-patch/README.md`。

## 环境速查

| 项 | 位置 |
| --- | --- |
| 仓库 | `/root/oot3d-symbian`，远端是 GitHub 私有仓库 `yeatse/oot3d-symbian`（`origin` = `git@github-oot3d:…`，用本机专属的 deploy key） |
| 游戏文件 | `/root/oot3d-local/game/{code.bin,exheader.bin,romfs/,title.json}` |
| 原始 CIA | `/root/oot3d-local/input/b-zeldaoot3dc.cia`（已解密，不需要任何密钥） |
| 分析用 Python | `/root/.venvs/oot3d`（capstone、pyctr、pytest） |
| Symbian SDK | `/root/symbian-sdk`（symbian-platform 0.3.3，CLI 在 `/root/.venvs/symbian`） |
| EKA2L1 源码与构建 | `/root/EKA2L1`，Release 构建在 `build/`，可执行文件 `build/bin/eka2l1_qt` |
| EKA2L1 控制 API | `http://127.0.0.1:8767/v1`（`GET /v1` 列出全部端点） |
| EKA2L1 数据目录 | `/.local/share/EKA2L1`（服务进程没有 `HOME`，所以落在根目录下） |

`source scripts/env.sh` 会设好以上路径和 PATH。

## 常用流程

```sh
source scripts/env.sh
pytest tests                                   # 工具单元测试
tools/analyze_codebin.py --game local_assets/game --output local_assets/generated --layout-only
(cd runtime && symbian app build --project .)  # 只构建 runtime
scripts/run_runtime.sh 60                      # 构建、打 SIS、装进 EKA2L1、启动，打印 OOT3D 日志
tools/validate_shaders.py path/to/shaders      # 严格校验 GLSL ES 1.00
scripts/eka2l1_restart.sh OOT3D_TRAP_ENABLE=1  # 带环境变量重启模拟器
scripts/runtime_ctl.sh start                   # 后台运行，之后 key/touch/shot/frames/stop 交互驱动
```

`scripts/run_runtime.sh` 每次运行的证据都放在 `runtime/.symbian/runs/attached-*/`：`launch.json`、
`screenshot.png`，以及只截取这一次运行的 `emulator.log`。客体 panic 时退出码非零。
验收时要看截图，并在日志里扫一遍 panic、access violation 和 `MISSED_RELOC`。
新启动的应用要等大约 20 秒画面才稳定。脚本只摘出 `OOT3D`、`MISSED_`、panic 和 access violation
几类行，模拟器自己的错误（比如内核报的互斥量错误）要直接看 `emulator.log`。
运行目录里的 `emulator.log` 可能没刷完，看起来像卡死；以常驻日志 `/.local/share/EKA2L1/EKA2L1.log` 里最后一次 `OOT3D runtime start` 之后的内容为准。
`OOT3D_LINES` 是先 `head` 截断再过滤，行数不够也会看起来像卡死。IPC 日志每个（服务, 命令）只打第一次。

服务器只有 1 核 2GB 内存。EKA2L1 增量编译几个文件可以接受，全量重编要很久，尽量避免。
不要在服务器上同时跑多个重编译任务。

## 代码约定

- C++：C++20，遵循 SDK 生成的 `runtime/.clang-format`。错误用返回值或 Symbian 错误码传递，
  不用异常。汇编用 GNU 语法、`.syntax unified`、`.arch armv6k`。
- Python：3.14，Black/Ruff 80 列，Google 风格 docstring。工具都是可执行脚本，并配
  `tests/` 下的 pytest 测试。
- 注释一律英文，一两行就够，只写代码本身表达不出来的约束。来龙去脉写进 `docs/`。
- `runtime/src/patch_format.h` 和 `tools/patch_format.py` 是同一份二进制契约，改一边必须
  同步改另一边，并递增 `version`。

## 什么时候停下来问用户

- 要修改 SPEC 规定的契约或铁律（比如 `docs/risks.md` 里建议的逐点跳板方案会改动补丁格式）。
- 需要真机（Nokia 808）验证：画面、声音、性能，以及 TPIDRURO、代码 chunk 权限等只能在硬件上
  确认的行为。
- 需要用户之外的资源：其他游戏版本、固件、SDK、付费工具。
- 计划改动 `/root/EKA2L1` 里诊断开关以外的行为，或者需要整体重编 EKA2L1。
- 磁盘剩余空间低于 3GB，或者要删除 `/root/oot3d-local` 里的任何东西。

提交可以在服务器或 Mac 上直接推送到 `origin`。不要推送游戏数据，也不要改仓库的可见性。

能从代码、文档或实测中得出结论的，自己判断，并把理由记进 `docs/decisions.md`。
