# 目标版本事实：CTR-P-AQEW

由 `tools/extract_cia.py` 从 `oot3d-local/input/b-zeldaoot3dc.cia` 导出（2026-12-11），完整结果在 `local_assets/game/title.json`。

## 身份

| 项 | 值 |
| --- | --- |
| 产品码 | `CTR-P-AQEW` |
| 程序 ID | `000400000008F900` |
| NCCH 版本 | 2 |
| CIA sha256 | `e508da6692fe1856f13721ea5f8cf6386f988f1c747319434811c5834dfd2ddc` |
| code.bin（解压后）sha256 | `a81f237b97cbf2db8d891915699cf4c5d11dcbf1e937dc1c0d5aae564994f9d4` |
| exheader.bin sha256 | `a202084eb37014f22ff9364913e1b6cba5d66904508f9b93f2b3809c52065705` |
| NCCH 加密 | 无（NoCrypto） |
| ExeFS .code 压缩 | 有（解包时已解压） |

## 代码布局（exheader）

| 段 | 虚拟地址 | 页数 | 字节数 | code.bin 偏移 |
| --- | --- | --- | --- | --- |
| .text | `0x00100000` | 976 | 3,994,564 | `0x000000` |
| .rodata | `0x004D0000` | 50 | 203,520 | `0x3D0000` |
| .data | `0x00502000` | 103 | 419,992 | `0x402000` |
| .bss | 紧接 .data | — | 414,344 | — |

- 三段按页连续排布，code.bin 大小 4,624,384 = 1129 页 × 4KB。
- `orig_img_end = 0x005CE000`（`.data` 起始地址加上 `.data` 与 `.bss` 的字节数，再按页对齐）。
- 主线程栈 16KB（exheader `stack_size`）。

## 指令粗扫（2026-12-11）

对 `.text` 逐个 32 位字做掩码匹配。字面量池里的数据也会被误计入，**只能当量级参考**，
准确数字以 M1 分析器输出的审计报告为准。

| 模式 | 次数 |
| --- | --- |
| `MRC p15,0,Rd,c13,c0,3`（读 TPIDRURO） | 127 |
| 读写 TPIDRURW（`c13,c0,2`） | 0 |
| ARM 态 `SVC`（条件为 AL） | 259 |
| LDREX / STREX | 33 / 32 |
| LDREXB/H/D | 5 |
| CLREX | 8 |
| 跳到 Thumb 的 `BLX imm` | 2 |

SVC 编号分布（编号 < 0x80，次数）：0x32×112、0x23×62、0x28×33、0x0A×15、0x18×9、0x19×7、
0x03×2、0x1F×2、0x20×2，以下各 1 次：0x01、0x08、0x09、0x14、0x17、0x1E、0x21、0x22、0x25、
0x27、0x2D、0x35、0x38、0x3A、0x3C。

## M1 分析器结果（2026-12-20）

递归下降反汇编，规则见 [bring-up.md](../bring-up.md#重定位与补丁)。

| 项 | 值 |
| --- | --- |
| ARM 代码 / 字面量与数据 / 未解码 | 3,717,324 / 265,316 / 11,924 字节 |
| Thumb 代码 | 无 |
| 函数 / 指令 / 字面量字 | 13,685 / 929,331 / 66,309 |
| 跳转表 / 未解析的间接跳转 | 444 / 500 |
| SVC 站点 | 264（5 处带条件） |
| MRC TPIDRURO 站点 | 127（1 处带条件），Rd：r4×111、r0×11、r1×3、r2×1、r5×1 |
| 补丁 | 406：`SVC_INLINE_BL` 248、`SVC_WRAPPER_B` 16、`TLS_INLINE_BL` 123、`TLS_SITE_B` 4、`REGION_BASE_SITE` 4（`0x00100250` 堆、`0x00101D1C` AUX、`0x00101D30` MAP、`0x00276F18` VRAM）、`REGION_IMM_SITE` 11 |
| 重定位 | 34,202 项，`IMG_DELTA` 34,188、`SHARED_CONFIG` 2、`SHARED_PAGE` 7、`REGION_BASE` 5（VRAM）。[核对依据](../bring-up.md#aqew-重定位覆盖与风险) |

SVC 编号分布：0x32×112、0x23×66、0x28×33、0x0A×15、0x18×9、0x19×7、0x03×3、0x1F×2、0x20×2，
以下各 1 次：0x01、0x08、0x09、0x14、0x17、0x1E、0x21、0x22、0x25、0x27、0x2D、0x35、0x38、0x3A、0x3C。
和粗扫的差别来自带条件的 SVC（粗扫只数了 AL）。

## RomFS

- 解包后 436MB、1771 个文件。
- 顶层目录：`actor`、`ending`、`kankyo`、`menu`、`message`、`misc`、`scene`、`sound`；
  顶层文件：`CmbVShader.shbin`、`profile.shbin`。
