# 进度

## 里程碑

| 阶段 | 状态 | 门禁证据 |
| --- | --- | --- |
| 环境搭建 | 完成 | 见下方日志 2026-12-11 |
| M0 工具链与 EKA2L1 陷阱基座 | 完成 | 见下方日志 2026-12-11 M0、M0 GDB |
| M1 离线分析器 | **下一步** | — |
| M2 加载器 + 最小 HLE，跑到首帧提交 | 未开始 | — |
| M3 PICA200 → GLES2 与输入 | 未开始 | — |
| M4 音频、存档、全流程回归 | 未开始 | — |
| M5 真机诊断与发布打包 | 未开始 | — |

## M0 任务拆解

SPEC M0 按 D2、D6 修订后的内容：

1. [x] 工具链：`symbian app build` 能构建 `runtime/`（D2）。
2. [x] 陷阱补丁：在 `/root/EKA2L1` 实现 `OOT3D_TRAP_ENABLE` 开关，要点见 `docs/risks.md`
   R1 和 R3、`eka2l1-patch/README.md`。导出补丁文件，重编 EKA2L1。
3. [x] 用户告诉模拟器陷阱参数的方式：SPEC 允许用调试 SVC 或固定日志标记二选一。
   用日志标记就不必改 Symbian exec 表，实现更简单。
4. [x] GDB：确认 EKA2L1 Qt 前端打开 `enable-gdb-stub` 后，`gdb-multiarch` 能连上并在陷阱处停下（D6）。
5. [x] 自检程序 `selftest`（作为 runtime 的另一个 target，或者单独的 SDK 项目）：
   - `RChunk::CreateLocalCode` 分配内存，写入 ARMv6 机器码，调用 `User::IMB_Range` 后执行，
     检查返回值；
   - 同一个 chunk 里写入数据再执行代码（R7）；
   - LDREX/STREX 及其 B/H/D 变体、CLREX（R8）；
   - 在两个线程里分别切到 256KB 对齐的槽位栈，用 TLS 桩算出各自的 TLS 基址（R4）；
   - 故意读一次 `0x00100004`：陷阱打开时日志里出现 `MISSED_RELOC`，并命中 GDB 断点。
6. [x] 门禁：在 dynarmic 和 dyncom 两个后端各跑一遍自检程序。证据写到下方日志里。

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

### 2026-12-11 M0

- 陷阱补丁 `eka2l1-patch/0001-3ds-reloc-trap.patch` 已应用到 `/root/EKA2L1`（基于 `157e0afdc`）并重编。
  行为与日志格式见 `eka2l1-patch/README.md`。
- 自检程序在 `selftest/`，用 `scripts/selftest.sh [--expect-trap]` 运行。机器码写进
  `RChunk::CreateLocalCode` 分配的 chunk 执行。
  808 上 CreateLocalCode 给的 chunk 在 `0x05A06000`，远离原始镜像范围。
- 门禁结果（`selftest/.symbian/runs/` 下的运行目录在本机，不进仓库）：

  | 后端 | 陷阱 | 结果 |
  | --- | --- | --- |
  | dynarmic | 开 | 11/11 通过；`MISSED_RELOC guest_pc=0x05A06110 orig_pc=0x00100110 addr=0x00100004 is_write=0` |
  | dyncom | 开 | 11/11 通过；同上，另有 `MISSED_TLS guest_pc=0x05A06100 orig_pc=0x00100100` |
  | dyncom | 关 | 11/11 通过，没有任何陷阱输出 |
  | dynarmic | 关 | 11/11 通过，没有任何陷阱输出 |

  dynarmic 报出的 PC 在这个用例里也是精确的，但 MISSED_TLS 只有 dyncom 有钩子。
- 自检发现 dyncom 的 `STREXD` 只写入低 32 位（传了 `RM` 而不是拼好的 64 位值），高字被清零。
  修复是 `eka2l1-patch/0002-dyncom-strexd-value.patch`，属于通用模拟器缺陷，已提交上游 PR EKA2L1#1101（带 difftest 用例）。
- 另外两处 EKA2L1 与真机不一致，暂不处理，自检绕开了它们：
  - 访问错误杀线程用的是 `terminate`（`ExitType()==1`），真机是 `KERN-EXEC 3` panic。退出原因 3 本身正确，
    可以从 logon 的完成码拿到。
  - 808 上 `RThread::ExitReason()` 返回 `0x004C0047` 这样的垃圾值，怀疑是 Belle FP2 exec 重编号没覆盖到。
- GDB 受阻：打开 `enable-gdb-stub` 后前端启动时就阻塞等待连接，此时还没有客体线程。
  gdb 连上后发 `m0,4`，gdbstub 的 `read_memory` 解引用空的 `current_thread`，模拟器 SIGSEGV，gdb-multiarch
  随后 abort。`read_memory` 还会把 `< 0x400000` 的地址改写成进程数据段地址，和 3DS 原始地址范围冲突。
  要继续 D6 需要先修 gdbstub。注意 gdbstub 监听 `0.0.0.0:24689`，只在调试时短暂打开。
- 服务器升级到 2 核，新增 2GB swap（`/swapfile`，已写进 fstab），`ninja -j2` 不再触发 OOM。

### 2026-12-11 M0 GDB

- `eka2l1-patch/0003-gdbstub-null-thread.patch`：gdbstub 在还没有客体线程时（启动阶段就要等 gdb 连接）
  读写内存、写寄存器、删断点都会解引用空的 `current_thread`，改为回退到当前进程，没有进程时回 `E01`。
  另外在 `OOT3D_TRAP_ENABLE=1` 时只监听 `127.0.0.1`，并且不再把 `< 0x400000` 的地址改写成数据段地址。
- `0001` 补充：命中陷阱交给 GDB 后，出错的那条指令仍会执行完，随后的 reschedule 会把执行后的寄存器
  存回线程上下文。现在在交给 GDB 时保存出错时的上下文，reschedule 前装回 CPU。
- 验证（dyncom，`OOT3D_TRAP_BREAK=1`）：gdb 先连上并 `continue`，再跑自检。

  ```text
  Thread 2 "stale_read" received signal SIGTRAP, Trace/breakpoint trap.
  STOP pc=0x05a06110 lr=0x81edcaa9 r0=0x00100004
  => 0x5a06110:  ldr r0, [r0]
  ```

  PC 是出错指令，`r0` 还是执行前的值。这个模式下模拟器停在 GDB 里，自检自然不会跑完。
- 这个 gdbstub 不支持 `detach`，结束调试时直接退出 gdb，再用 `eka2l1_restart.sh` 重启前端。
- 收尾后重新跑了一遍 `scripts/selftest.sh --expect-trap`（dyncom），11/11 通过。
