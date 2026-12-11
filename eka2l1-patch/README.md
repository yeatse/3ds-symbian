# EKA2L1 诊断补丁

只用于本项目的诊断补丁，应用到 `/root/EKA2L1`。不往 EKA2L1 上游提交（D3）。

## 规则

- 每个补丁一个文件，按 `NNNN-topic.patch` 编号，用
  `git -C /root/EKA2L1 diff > eka2l1-patch/NNNN-topic.patch` 导出。
  在本文件末尾的表格里记录它基于的 EKA2L1 提交。
- 全部行为由环境变量开启，默认关闭。关闭时不能改变模拟器的任何行为或性能特征，
  也不能输出额外日志。
- `/root/EKA2L1` 更新到新提交后，用 `git apply --3way` 重新应用补丁，重编，再跑一遍 M0 自检程序。
- 补丁应用在工作树上，不提交进 `/root/EKA2L1` 的分支，以免和上游同步时混在一起。

## 0001-3ds-reloc-trap（M0，待实现）

SPEC §3 的 PC 过滤陷阱。

- 开关：`OOT3D_TRAP_ENABLE=1`；`OOT3D_TRAP_BREAK=1` 时命中陷阱后进入 GDB。
- 参数来源：runtime 在日志里输出一行固定标记，告诉模拟器 `guest_chunk_base`、
  `guest_chunk_end`、`orig_img_end`、`delta`。补丁通过 HLE 日志或 `RDebug::Print` 的钩子读到这一行
  后开始监视。具体格式和 runtime 在 M0 一起确定，确定后写进本文件。
- 拦截位置：`src/emu/mem/src/mmu.cpp` 的 `read_*_data` / `write_*_data`，以及独占读写入口。
  - 落在陷阱范围里的页不能调用 `set_tlb_page`，否则后续访问会绕过回调（`docs/risks.md` R1）。
  - `< 0x00400000` 的地址没有映射，会走访问错误路径，在那里也要按同样格式报告。
  - PC 从 `arm::core` 读取。dynarmic 后端在回调里读到的 PC 是否精确到出错指令需要验证；
    不精确时，陷阱期间切到 dyncom 后端。
- 附加检查：PC 落在客体 chunk 里、并且执行了 `MRC p15,0,Rd,c13,c0,3` 时，报告
  `MISSED_TLS`（R3）。
- 日志格式（`tools/merge_reloc_hits.py` 依赖这个格式）：

  ```text
  MISSED_RELOC guest_pc=0x%08X orig_pc=0x%08X lr=0x%08X addr=0x%08X is_write=%d
  ```

## 已有补丁

| 文件 | 基于的 EKA2L1 提交 | 说明 |
| --- | --- | --- |
| （暂无） | | |
