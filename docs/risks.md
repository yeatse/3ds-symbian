# 风险与待验证假设

立项时对 SPEC 做技术审查的结果。每条注明证据来源、影响到哪个里程碑，以及建议做法。
条目结论有变化时，把结论追加到条目末尾，不要删除原文。

## R1 镜像地址范围与 Symbian 进程本地数据区重叠（M0、M2）

- 事实：本版本的镜像占 `0x00100000–0x005CE000`（见 `title-aqew.md`）。EKA2L1 对
  9.5 及以上版本（808 是 epoc100）使用 flexible 内存模型：`0x00000000–0x003FFFFF` 是空指针陷阱区，
  `0x00400000` 起是进程本地数据区，宿主 EXE 的数据、堆和栈都在这里
  （`src/emu/mem/include/mem/page.h` 的 `local_data`，`src/emu/system/src/epoc.cpp` 的模型选择）。
- 影响：漏修的指针如果指向 `< 0x400000`，会直接触发访问错误（KERN-EXEC 3）；如果指向
  `0x400000–0x5CE000`，就会**悄悄读写宿主自己的数据**，真机上也一样。这正是 SPEC §3
  要求按 PC 过滤内存总线访问的原因。
- 实现要点：EKA2L1 的 CPU 后端带软件 TLB。`mem/src/mmu.cpp` 的 `read_*_data` /
  `write_*_data` 只在 TLB 未命中时才会被调用，命中后就调用 `set_tlb_page` 把页缓存起来。
  陷阱打开时，落在 `[0x00100000, orig_img_end)` 里的页**不能写进 TLB**，否则同一页之后的访问
  都会漏报。`< 0x400000` 的访问本来就会进入访问错误路径，在那里也要按同样格式打印
  `MISSED_RELOC`。

## R2 内联 SVC 很多，BL 补丁会破坏 LR（M1、M2）

- 事实：粗扫 `.text` 时，ARM 态 SVC 约 259 处，其中 0x32 SendSyncRequest 约 112 处、
  0x23 CloseHandle 约 62 处、0x28 GetSystemTick 约 33 处（见 `title-aqew.md`），说明大量 SVC
  被编译器内联，不只出现在包装函数里。
- 影响：客体的 SVC 一旦在 Symbian 上原样执行，就会被当成 Symbian 自己的 exec 调用，后果
  不可预测，所以**每一处都必须打补丁**，包括 Thumb 态的 SVC（`0xDFxx`）。SPEC 的
  `PATCH_SVC_INLINE_BL` 要求 LR 已经是死值，内联站点很可能有一部分不满足这个条件。
- 建议方案（**会改动 SPEC 的补丁格式，实施前需要用户确认**）：采用逐点跳板。把每个 SVC 或 MRC
  站点替换成无链接的 `B site_stub_N`，由 runtime 在加载时为每个站点生成一段桩代码：保存现场、
  调用 HLE、还原寄存器后 `B site+4`。这样完全不碰 LR，也就不需要做 LR 活跃度分析，代价是
  跳板区多出几 KB。条件执行的站点用带条件的 `B`，条件不成立时自然落到下一条指令。
- M1 结论（2026-12-11）：SVC 全部能用 SPEC 原格式处理。264 处里 248 处 LR 已死（`SVC_INLINE_BL`），
  16 处在叶子包装函数里（`SVC_WRAPPER_B`），其中 3 处是 `svc; bx lr` 尾部，直接在 SVC 上打补丁。
  MRC 有 4 处内联站点之后 LR 仍活跃，SPEC 原格式表达不了，需要逐点跳板（只用于这 4 处也行）。
  这会改动补丁格式，等用户确认。用户已确认，按 D9 只给这 4 处加逐点跳板（`PATCH_TLS_SITE_B`）。

## R3 TPIDRURO 被 Symbian 自己占用；漏掉的 MRC 在 EKA2L1 里不会报错（M1、M2）

- 事实：Symbian 内核用 TPIDRURO（`c13,c0,3`）存放线程相关的值（SDK 的
  `include/platform/cpudefs.h` 里有 `GET_RWRO_TID`）。EKA2L1 的 Dynarmic 后端里，客体读
  TPIDRURO 固定返回 0（EKA2L1 提交 57ca8dc94）。
- 影响：漏补的 `MRC p15,0,Rd,c13,c0,3` 在模拟器里会读到 0，在真机上会读到 Symbian 的值，
  两种情况都不会触发 `MISSED_RELOC`。
- 建议：陷阱补丁同时报告"PC 落在客体 chunk 里的 MRC c13,c0,3"。分析器的 MRC 普查要
  覆盖整个 `.text`，并和 Capstone 反汇编结果交叉核对。

## R4 256KB 对齐栈 TLS 依赖"客体代码只在槽位栈上运行"（M2）

- SPEC 的 TLS 桩通过 SP 计算出 TLS 地址。Symbian 的 `RThread` 栈由内核分配，地址不受我们控制，
  所以每个客体线程的入口桩必须先把 SP 切到自己的槽位，任何回调客体代码的 HLE 路径也必须
  在槽位栈上运行。
- 槽位大小 256KB，主线程按 exheader 要求的栈大小是 16KB，空间足够。槽位数乘以 256KB 要计入
  内存预算（见 R6）。
- 验证：M0 自检程序增加一项测试，从不同线程调用 TLS 桩，确认算出的 TLS 基址正确。

## R5 从 MISSED_RELOC 推不出该修哪个字（M2）

- 陷阱只知道"哪条指令访问了哪个旧地址"，不知道这个旧地址存放在镜像里的哪个字。
  `merge_reloc_hits.py` 目前只做到解析和汇总这一步。
- 建议：如果出错指令的基址寄存器来自 `LDR Rx,[PC,#imm]`，那么那个字面量就是要修的字；
  其余情况需要分析器做局部数据流，或者在陷阱里顺带打印寄存器现场，交给人工判断。

## R6 内存预算（M2、真机）

- 游戏通过 `svcControlMemory` 申请应用堆和线性堆，实际大小 M2 时实测后填进 `title-aqew.md`。
  808 上单个进程能申请的 RChunk 大小、以及 EKA2L1 对这一点的模拟都还没有验证。
- 预算包括：镜像 4.8MB、跳板区、应用堆、线性堆、各线程栈槽位、纹理缓存、Symbian 自身占用。

## R7 一个代码 chunk 同时承载可执行代码和可写数据（M0）

- SPEC 把 .text 到 .bss 整块放进 `RChunk::CreateLocalCode()`，要求这个 chunk 在用户态
  可读、可写、可执行。EKA2L1 和真机都需要验证。M0 自检程序必须覆盖"在同一个 chunk 里写数据，
  再执行该 chunk 里的代码"这一场景。

## R8 独占访存指令（M0）

- 粗扫约有 33 处 LDREX/STREX、5 处 LDREXB/H/D、8 处 CLREX。ARM1176 支持这些指令。
- M0 自检：dynarmic 全部正确；dyncom 的 STREXD 丢高 32 位，已由 `eka2l1-patch/0002` 修复，
  其余变体和 CLREX 正确。

## R9 存在少量 Thumb 代码（M1）

- 粗扫发现 2 处跳到 Thumb 的 `BLX imm`。递归下降反汇编时要正确处理 ARM/Thumb 切换。
- M1 结论（2026-12-11）：递归下降后没有 Thumb 代码。粗扫看到的 2 处 `BLX imm`（`0x002F1748`、
  `0x003048B0`）都是同一个字 `0xFBC00000`，是浮点常量，不是指令。
  Thumb 代码里没有 MRC，但可能有 SVC。

## R10 性能（M3 以后）

- 3DS 应用核心 268MHz；808 是单核 1.3GHz，但要把游戏的多个线程放在一个核上复用，再加上 HLE 和
  GPU 转换的开销。性能结论以真机测得的帧时间为准，不要用 EKA2L1 在服务器上的帧率推断。

## R11 RomFS 部署（M2）

- RomFS 解包后 436MB、1771 个文件。在 EKA2L1 里可以放到 E: 盘（卡）的 `E:\oot3d\romfs\`，
  真机上同样需要卡上有足够的空间。

## R10 镜像内取值的误判（M1、M2）

- 事实：rodata/data 里落在镜像范围内的字有 1.6 万个，其中约 6,000 个其实是 UTF-16 文本、
  成对的 16 位表项，或者指向 ARM 指令中间、奇数地址的整数（比如 LCG 常量 `0x0019660D`、
  掩码 `0x003FFFFF`）。
- 做法：只重定位高置信度的值。指向已解码指令起点、字面量池或 .text 以外的值算高置信度；
  奇数地址、指令中间、两侧都是 `0x00XX00YY` 的字算低置信度，不改。字面量或数据里指向未解码
  .text 的值也会重定位，抽查到的都是真函数、字符串或表。
- 影响：漏修的指针会被陷阱报成 `MISSED_RELOC`，可以查到；把非指针当指针改掉不会报错，
  只会悄悄改坏数据。所以宁可漏也不多改。M2 查陷阱命中时先看 `pointers.tsv` 里有没有这个地址。
