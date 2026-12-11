# 决策记录

对 `SPEC.md` 的修订和已定决策。与 SPEC 冲突时以本文件为准。新决策追加在末尾，
写明日期、谁拍板、理由和对 SPEC 的影响。

## D1 目标版本：CTR-P-AQEW（2026-12-11，用户确认）

- 用户手里的资源是中文版 `CTR-P-AQEW`，程序 ID `000400000008F900`，NCCH 版本 2。
  SPEC §0 原本建议用美版 v1.0。
- 固定以这一份为唯一目标。哈希和布局见 `docs/title-aqew.md`。
- 影响：zeldaret、Randomizer 等社区符号和偏移都基于美版或欧版，只能用来对照理解，
  分析结果必须来自本版本的 code.bin。

## D2 工具链：symbian-platform SDK（2026-12-11，用户确认）

- runtime 用 `/root/symbian-sdk`（symbian-platform 0.3.3）构建：clang/lld，ARMv6 目标，
  原生完成 ELF→E32 转换，按 `symbian.toml` 的 `[package]` 表打 SIS。
- 替代 SPEC 里的 `arm-none-eabi-gcc + elf2e32 + makesis`：
  - SPEC M0 第 1 项改为"`symbian app build` 能构建 runtime"，已经满足。
  - `runtime/CMakeLists.txt` 使用 SDK 的 `symbian_add_executable`，不手写工具链。
  - `runtime/pkg/oot3d_symbian.pkg` 取消，打包信息放在 `runtime/symbian.toml`。
- 浮点：SDK 默认 soft-float。需要硬件浮点时设 `SYMBIAN_TARGET_FPU=vfpv2`，生成 VFPv2
  指令，但调用约定仍是 soft-float，等价于 SPEC 要求的 `-mfpu=vfp -mfloat-abi=softfp`。
  游戏代码本身的 VFP 指令照原样执行，不受这个选项影响。
- 待定（M0 内决定，不需要问用户）：是否默认打开 vfpv2，以实测结果为准。

## D3 EKA2L1 陷阱补丁：环境变量开关，直接改 /root/EKA2L1（2026-12-11，用户确认）

- 补丁文件存放在 `eka2l1-patch/`，应用到服务器上的 `/root/EKA2L1` 工作树，重新构建后使用。
- 由环境变量 `OOT3D_TRAP_ENABLE=1` 开启，默认关闭，平时使用不受影响。
- 这是诊断工具，不往 EKA2L1 上游提交。

## D4 仓库只放服务器本地（2026-12-11，用户确认；已被 D7 取代）

- `/root/oot3d-symbian`，只有本地 git，没有远端。以后需要远端再定。

## D5 游戏资源放在仓库外（2026-12-11）

- 原始 CIA 和解包结果放在 `/root/oot3d-local/`（权限 700）。仓库里的 `local_assets` 是指向它的
  软链接，并被 gitignore，以满足 SPEC §0 第 5 条。
- 解包用 `tools/extract_cia.py`，只接受已解密（NoCrypto）的 NCCH，不含也不需要任何主机密钥。

## D6 模拟器运行方式：连接常驻的 EKA2L1（2026-12-11）

- `symbian app run` 已配置为连接常驻的 EKA2L1（全局设置 `control = http://127.0.0.1:8767`，
  实现在 symbian-platform 的 `eka2l1-attached` 分支）。它的流程是构建、打 SIS、通过模拟器
  自己的安装器安装、按 UID 启动、截图，再等应用退出或超时。
- 这种方式不能用 `sdk-debug` 起带 GDB 的独占实例。需要 GDB 时，在 EKA2L1 的 `config.yml`
  里打开 `enable-gdb-stub`，用 `scripts/eka2l1_restart.sh` 重启，再用
  `gdb-multiarch` 连接 `localhost:24689`（M0 时验证这条路能不能走通）。

## D7 GitHub 私有仓库，开发留在服务器，可一键迁移（2026-12-11，用户确认）

- 远端：`yeatse/oot3d-symbian`（private）。每台开发服务器有自己的 deploy key（只对本仓库可写，
  私钥在 `/root/.ssh/oot3d_deploy`），通过 `~/.ssh/config` 里的 `github-oot3d` 别名推送。
  服务器上不存放用户账号的通用 GitHub 凭据。
- 开发尽量都在服务器上进行。换服务器用 `scripts/migrate.sh`，见 `docs/migration.md`。
- 游戏数据和 EKA2L1 数据只在服务器之间直接复制，不经过 GitHub。

## D8 M1 分析器的判定规则（2026-12-11）

- `svc #N; bx lr` 不在函数入口时（比如函数尾声恢复 LR 之后），把 SVC 本身当包装函数入口，
  打 `SVC_WRAPPER_B`。它和入口处的同编号包装函数行为相同；同一编号如果有两种函数体，
  分析器报错，不打补丁。
- 重定位只做高置信度的值，规则见 `risks.md` R10。
- `APP_HEAP_BASE` 只认 ControlMemory 调用前 0x100 字节内用到的 `0x08000000` 字面量。本版本
  没有这样的字面量，堆基址由 runtime 在 ControlMemory 的 HLE 里通过出参返回。
  （M2 补记：游戏不用这个出参，堆基址来自一条 `mov` 立即数，见 D10。）
- capstone 5.0.7 的寄存器访问信息有两处不对：`bx lr` 不算读 LR，`svc` 算写 LR。解码器按指令
  编码自己修正，否则 LR 活跃度会整体出错。

## D9 补丁格式 v2：新增 `PATCH_TLS_SITE_B`（2026-12-11，用户确认）

- 4 处内联 MRC 之后 LR 仍活跃（见 `status.md` M1 日志），`TLS_INLINE_BL` 会破坏 LR。
- 新增 `PATCH_TLS_SITE_B = 5`：在站点放 `B(cond)`，跳到 runtime 为该站点生成的桩
  `bic Rd, sp, #0x3FC00; bic Rd, Rd, #0x3FC; b site+4`，完全不碰 LR，条件不成立时直接执行下一条。
  `arg0` 是 Rd（0–12）。
- 只用于 LR 活跃的 MRC；其余站点仍用 SPEC 原来的类型。`FORMAT_VERSION` 升到 2，
  `tools/patch_format.py` 和 `runtime/src/patch_format.h` 同步修改。
- 桩的编码参考 `tools/codebin/patching.py` 的 `tls_site_stub`，门禁测试会检查它。跳板区内桩的位置
  由 runtime 决定。

## D10 补丁格式 v3：新增 `PATCH_HEAP_BASE_SITE`（2026-12-11，用户确认）

- M2 实测：启动代码 `0x00100250` 用 `mov r0, #0x8000000` 把应用堆基址交给分配器初始化，
  不读 ControlMemory 的出参；堆增长时按 `0x08000000 + 偏移` 算 ControlMemory 的地址参数。
  runtime 的 ControlMemory 按偏移处理地址参数，所以只剩这一条立即数要改。不改的话分配器
  会把 `0x0800xxxx` 当成堆，读写落到别的 chunk 上，最后访问违例。
- 新增 `PATCH_HEAP_BASE_SITE = 6`：站点放 `B(cond)` 到 runtime 生成的桩
  `ldr Rd, [pc]; b site+4; .word 堆基址`，`arg0` 是 Rd（0–12）。和 `TLS_SITE_B` 共用逐点桩区。
  `FORMAT_VERSION` 升到 3。runtime 在加载镜像之前先建好堆 chunk，桩里直接写宿主地址。
  顺带实现了 `REL_APP_HEAP_BASE`。
- 分析器规则：ARM 的 `mov Rd, #0x08000000`，前后 0x40 字节内、同一函数里有对"堆相关函数"的调用
  （ControlMemory 包装函数，以及直接调用它们的函数）。本版本 4 处这样的立即数里只有这一处命中，
  另外 3 处是条件执行的位标志。报告列出命中的站点，合成测试同时覆盖命中和不命中两种情况。
