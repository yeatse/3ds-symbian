# AGENTS.md — SM3DL-Symbian

先读 [docs/development.md](docs/development.md)。重定位、HLE、渲染和音频的设计依据见 `../oot3d-symbian/docs/bring-up.md`，
性能结论见 `../oot3d-symbian/docs/performance.md`，GPU 上限见 [docs/reference/bcm2763.md](docs/reference/bcm2763.md)。
那边的地址、计数和场景数据只适用于 AQEW，不能套用。

## 硬性约束

- 游戏原始文件和导出产物只放 `~/Developer/sm3dl-local/`（权限 700），`local_assets` 是指向它的软链接。
  不提交进 git，不发给外部服务，不在文档里大段贴反汇编或资源内容。
- 解包工具不带主机密钥，也不解密，只接受已解密的 CIA 或 CCI。
- 客体代码补丁必须等长原位替换。写完代码后、进入客体前调用 `User::IMB_Range`。
- 遇到未实现的 SVC、IPC 命令或格式，打印现场后中止，不静默吞错。
- `runtime/src/patch_format.h` 和 `tools/patch_format.py` 同步修改并递增版本号。
- EKA2L1 只改工作树、不提交。诊断补丁在 `../oot3d-symbian/eka2l1-patch/`，`OOT3D_TRAP*`、`OOT3D_EDGE*`
  是它们的协议名，本工程沿用，不要改名。
- 不动 OoT3D 的模拟器目录和 18767 端口，本工程用 `sm3dl-local/desktop` 和 18768。
- 代码和注释用英文，C++20，按 `runtime/.clang-format`。
