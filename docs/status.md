# 进度

## 里程碑

| 阶段 | 状态 | 门禁证据 |
| --- | --- | --- |
| 环境搭建 | 完成 | 见下方日志 2026-12-11 |
| M0 工具链与 EKA2L1 陷阱基座 | **下一步** | — |
| M1 离线分析器 | 未开始 | — |
| M2 加载器 + 最小 HLE，跑到首帧提交 | 未开始 | — |
| M3 PICA200 → GLES2 与输入 | 未开始 | — |
| M4 音频、存档、全流程回归 | 未开始 | — |
| M5 真机诊断与发布打包 | 未开始 | — |

## M0 任务拆解

SPEC M0 按 D2、D6 修订后的内容：

1. [x] 工具链：`symbian app build` 能构建 `runtime/`（D2）。
2. [ ] 陷阱补丁：在 `/root/EKA2L1` 实现 `OOT3D_TRAP_ENABLE` 开关，要点见 `docs/risks.md`
   R1 和 R3、`eka2l1-patch/README.md`。导出补丁文件，重编 EKA2L1。
3. [ ] 用户告诉模拟器陷阱参数的方式：SPEC 允许用调试 SVC 或固定日志标记二选一。
   用日志标记就不必改 Symbian exec 表，实现更简单。
4. [ ] GDB：确认 EKA2L1 Qt 前端打开 `enable-gdb-stub` 后，`gdb-multiarch` 能连上并在陷阱处停下（D6）。
5. [ ] 自检程序 `selftest`（作为 runtime 的另一个 target，或者单独的 SDK 项目）：
   - `RChunk::CreateLocalCode` 分配内存，写入 ARMv6 机器码，调用 `User::IMB_Range` 后执行，
     检查返回值；
   - 同一个 chunk 里写入数据再执行代码（R7）；
   - LDREX/STREX 及其 B/H/D 变体、CLREX（R8）；
   - 在两个线程里分别切到 256KB 对齐的槽位栈，用 TLS 桩算出各自的 TLS 基址（R4）；
   - 故意读一次 `0x00100004`：陷阱打开时日志里出现 `MISSED_RELOC`，并命中 GDB 断点。
6. [ ] 门禁：在 dynarmic 和 dyncom 两个后端各跑一遍自检程序。证据写到下方日志里。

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
