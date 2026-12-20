# EKA2L1 诊断补丁

只用于本项目的补丁，应用到 `~/Developer/Repo/EKA2L1` 的工作树。

## 规则

- 每个补丁一个文件，编号 `NNNN-topic.patch`，用 `git diff -- <改动的文件>` 导出，并登记到文末表格。不要带进那个仓库里用户自己的改动。
- 不提交进 EKA2L1 的分支，不往上游提交。
- 诊断行为由环境变量开启，默认关闭，关闭时不改变模拟器的行为和日志。0004、0005 是正确性修复，始终生效。
- EKA2L1 更新后用 `git apply --3way` 重新应用，重编（`ninja -C build/host eka2l1_qt`），再跑 `scripts/emu.sh smoke`。

## 0001-3ds-reloc-trap

按 PC 过滤的旧地址陷阱。新增 `src/emu/common/{include/common,src}/guest_trap.*`，钩子在
`mem/src/mmu.cpp`、`mem/include/mem/mmu.h`、`cpu/src/dyncom/armstate.cpp`、
`kernel/src/svc.cpp`、`kernel/src/kernel.cpp`。

- 开关：`OOT3D_TRAP_ENABLE=1` 才会解析标记；不设时窗口恒为空，MMU 慢路径只多一次比较。
  `OOT3D_TRAP_BREAK=1` 时命中变成访问错误，交给已连接的 GDB（见下）。
- 参数通道：客体用 `RDebug::Printf` 输出下面这行，模拟器在 `debug_print` SVC 里解析，然后清空 CPU TLB。
  `delta` 必须等于 `base - 0x00100000`，否则整行被忽略并记一条 `malformed marker`。

  ```text
  OOT3D_TRAP base=0x%08x end=0x%08x img_end=0x%08x delta=0x%08x
  OOT3D_TRAP off
  ```

  `base`/`end` 是装 3DS 代码的 chunk，`img_end` 是原始镜像结束地址（AQEW 为 `0x005CE000`）。
  窗口是全局的，不区分进程：runtime 退出前应输出 `OOT3D_TRAP off`。
- 陷阱范围：`[0x00100000, img_end)` 去掉 `[base, end)`。范围内的页一律不进 CPU TLB，每次访问都会走到检查。
  - 未映射的地址（`< 0x00400000` 的部分总是未映射）：不论 PC 在哪都报告，随后照常走访问错误。
  - 已映射的地址：只在 PC 落在 `[base, end)` 时报告，因为 `0x00400000` 起可能是普通 chunk。
  - 取指落进范围（跳到没重定位的函数指针）总是报告，`is_write=2`。
  - 独占写入口 `write_exclusive` 同样检查。
- 日志（错误级别，`Memory` 类别），按 `(guest_pc, addr)` 去重，最多 4096 条：

  ```text
  MISSED_RELOC guest_pc=0x%08X orig_pc=0x%08X lr=0x%08X addr=0x%08X is_write=%d
  MISSED_TLS guest_pc=0x%08X orig_pc=0x%08X lr=0x%08X
  ```

  `is_write`：0 读，1 写，2 取指。PC 不在 `[base, end)` 时 `orig_pc` 写 `0xFFFFFFFF`。
  `MISSED_TLS` 来自 `MRC p15,0,Rd,c13,c0,3`，按 PC 去重。
- 精度：dyncom 的 `Reg[15]` 在访存回调里就是出错指令地址，`MISSED_TLS` 也只在 dyncom 里有钩子。
  dynarmic 的 PC 不保证精确，查漏修时用 dyncom 跑。
- GDB：`OOT3D_TRAP_BREAK=1` 并且前端开了 `enable-gdb-stub` 时，命中的访问失败，访问错误处理把
  出错线程交给 GDB 断点回调，而不是杀掉线程。出错时的上下文会保存下来，在 reschedule 前装回 CPU，
  所以 GDB 看到的是执行前的寄存器。没有连上 GDB 时线程会拿到 0 继续跑，所以只在调试时打开。

## 0004-kernel-condvar-mutex-handover

正确性修复，不受环境变量控制（例外于上面的开关规则）。runtime 的全局锁（`RMutex` + `RCondVar`）在多线程时
失去互斥，模拟器日志出现 `Calling signal with the caller not being the holder`。

- `condvar::unblock_thread` 先 `dewait` 再 `mutex::wait`。互斥量被别的线程持有时，`scheduler::wait`
  看到线程已是 ready 就直接返回，线程留在就绪队列里，没拿到锁就继续运行；它随后的
  `RCondVar::Wait` 又以持有者的名义释放了别人的锁。修复后这种情况线程保持阻塞，只排进互斥量的等待队列。
- `mutex::signal` 把锁交给等待者时没有把 `lock_count` 置 1，计数会变成负数，之后递归加锁会提前释放。

## 0005-gles-mirrored-repeat

正确性修复，不受环境变量控制。EKA2L1 的 GLES 层把 `GL_MIRRORED_REPEAT`（GLES2 核心枚举）当作非法参数，
纹理保持原来的 wrap 模式。OoT3D 的光晕（月亮、Navi）用四分之一贴图加镜像重复拼成整圆，于是画成了方框。

## 0006-thread-context

`RThread::Context`（Belle FP2 的 SVC `0x69`，v10 表的 `0x67`）。只在 `EKA2L1_THREAD_CONTEXT=1` 时返回目标线程的
R0–R15 和 CPSR，供 runtime 的 `cpu_profile` 采样器在桌面上验证 PC 和调用栈解析。没开时和原来一样不实现，只记一次错误。
桌面时间分布没有参考意义（GL 是模拟器 HLE），只用来验证工具链。

## 0007-desktop-trap-backend

依赖 0001。桌面版开启 `OOT3D_TRAP_ENABLE=1` 时，在 `System:info` 打印实际选择的 CPU 后端。
`tools/check_m4_logs.py` 接受桌面和 iOS 的启动记录，二者均须使用 dyncom。

## 0008-dyncom-edges

依赖 0001。用 Dyncom 同时开启 `OOT3D_TRAP_ENABLE=1` 和 `OOT3D_TRACE_EDGES=1`，日志过滤器
保留 `Memory:info`。在陷阱窗口内记录来自客体 chunk 的寄存器 BX（跳过 LR）、寄存器 BLX、
写 PC 的 ADD、MOV、CPY（跳过直接返回）和 LDR，包括通过条件检查的 LDR。部分 ARM 的
`MOV PC, Rm` 在 Dyncom 内部解码成 CPY。这里只记录这些指令，不能用它统计全部返回或直接分支。

`OOT3D_EDGE src=0x… dst=0x…` 使用原始镜像地址，chunk 外的目的地记为 `0xFFFFFFFF`。
统计游戏代码时按源地址排除镜像末尾之后的 HLE 跳板。按实际起点和目标去重，每次重新启用陷阱
清空记录。超过 32,768 对时报告 `OOT3D_EDGE limit reached` 并停记。关闭开关时不采集。
核查 AQEW 启动时可用 `0x001B2230` 的 781 个不同目标校验采集。只用于桌面定位，勿用于性能计时。

## 已有补丁

| 文件 | 基于的 EKA2L1 提交 | 说明 |
| --- | --- | --- |
| `0001-3ds-reloc-trap.patch` | `e23eb7180` | 陷阱、参数通道、`MISSED_TLS` |
| `0003-gdbstub-null-thread.patch` | `e23eb7180` | gdbstub 无线程时不崩；陷阱模式下只听本机、不改写低地址 |
| `0004-kernel-condvar-mutex-handover.patch` | `e23eb7180` | 条件变量唤醒、互斥量交接的两处内核错误 |
| `0005-gles-mirrored-repeat.patch` | `e23eb7180` | GLES 接受 `GL_MIRRORED_REPEAT` |
| `0006-thread-context.patch` | `1fc998a29` | `EKA2L1_THREAD_CONTEXT=1` 时实现 `RThread::Context` |
| `0007-desktop-trap-backend.patch` | `4f9f13168` | 开启 0001 的陷阱时记录桌面 CPU 后端 |
| `0008-dyncom-edges.patch` | `4f9f13168` | 依赖 0001，按需记录 Dyncom 间接跳转的起点和目标 |
