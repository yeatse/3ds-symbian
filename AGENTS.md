# AGENTS.md — OoT3D-Symbian

把《塞尔达传说：时之笛 3D》（3DS，`CTR-P-AQEW`）的 ARMv6K 代码原位重定位、打等长补丁，配上 Symbian HLE
运行时，在 Nokia 808 PureView（Belle FP2）上原生运行。游戏已能在 808 上连续游玩，当前主线是把复杂场景
做到稳定 30 FPS。开发和验证都在用户的 Mac 上，真机由用户测试。

## 去哪里看

| 想知道 | 文档 |
| --- | --- |
| 当前状态、下一步、构建运行、配置项、打包 | [docs/development.md](docs/development.md) |
| 重定位、补丁、HLE、渲染和音频为什么这样实现，真机踩过的坑 | [docs/bring-up.md](docs/bring-up.md) |
| 性能数据、已做和已否决的优化、剩余方向 | [docs/performance.md](docs/performance.md) |
| 目标版本的二进制事实、808 GPU 实测、原始规格 | [docs/reference/](docs/reference/) |

做性能改动前先查 performance.md 的“试过但不做”，避免重复实验。新结论写回对应的主题文档，直接改旧结论，
不另开日志。

## 硬性约束

- **版权隔离**：游戏原始文件和由它导出的产物只存放在 `/root/oot3d-local/`（服务器）和
  `~/Developer/oot3d-local/`（用户的 Mac），权限 700，仓库里的 `local_assets` 只是指向它的软链接，
  已被 gitignore。禁止把游戏数据提交进 git、拷到这两处以外的机器或发给任何外部服务，也不要在日志或文档里大段贴出反汇编原文和资源内容。
  地址、大小、计数、哈希这类脱敏元数据可以入库。
- 不要推送游戏数据，也不要改仓库的可见性。
- 客体代码补丁必须等长原位替换；TLS 用 256 KB 对齐栈槽，不依赖内核保存 TPIDRURW；写完代码后、进入客体前
  调用 `User::IMB_Range`。
- 着色器只用严格的 GLSL ES 1.00，并遵守 [808 的实测上限](docs/reference/bcm2763.md)。
- 不静默吞错：遇到未实现的 SVC、IPC 命令或格式，打印完整现场后中止。
- 只针对 `CTR-P-AQEW`。社区资料基于美版或欧版，偏移不能直接套用。
- `runtime/src/patch_format.h` 和 `tools/patch_format.py` 是同一份二进制契约，必须同步修改并递增版本号。
- EKA2L1 只改 `~/Developer/Repo/EKA2L1` 的工作树，不提交、不往上游提交；诊断行为由环境变量控制、默认关闭，
  补丁导出到 `eka2l1-patch/`。那里还有用户自己的未提交改动，不要动。
- 模拟器里的存档是用户的测试进度，跑之前备份，跑完核对或还原。

## 先问用户

- 改动补丁格式或上面的约束。
- 需要 808 真机验证，或需要用户之外的资源（其他游戏版本、固件、付费工具）。
- 改动 EKA2L1 里诊断开关以外的行为。
- 删除 `oot3d-local` 里的任何东西，或磁盘剩余空间低于 3 GB。

其余能从代码、文档或实测得出结论的，自己判断。提交可以直接推送到 `origin`。

## 代码约定

- C++20，按 `runtime/.clang-format`；错误用返回值或 Symbian 错误码传递，不用异常。汇编用 GNU 语法、`.arch armv6k`。
- Python 工具是可执行脚本，Google 风格 docstring，配 `tests/` 下的 pytest 测试。
- 注释用英文，只写代码表达不出来的约束。
- 实验结论为“采用”后就删掉旧分支和开关，不留长期并存的两条路径。
