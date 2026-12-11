# OoT3D-Symbian

Route B 移植：把《塞尔达传说：时之笛 3D》（3DS）的 ARMv6K 代码按原位重定位、等长打补丁，
配合 Symbian HLE 运行时，在 Nokia 808 PureView（Symbian Belle FP2）上原生运行。

- 规格：[SPEC.md](./SPEC.md)
- Agent 指南：[AGENTS.md](./AGENTS.md)
- 文档：[docs/](./docs/README.md)

仓库里不包含任何游戏数据。游戏文件放在 `/root/oot3d-local`，需要用户自己提供合法取得、
已解密的 CIA，再用 `tools/extract_cia.py` 解包。

```text
tools/          离线工具：解包、分析、补丁格式、着色器校验、陷阱日志汇总
runtime/        Symbian 运行时（symbian-platform SDK 项目）
eka2l1-patch/   EKA2L1 诊断补丁
scripts/        环境与模拟器脚本
tests/          工具单元测试
docs/           决策、进度、风险、环境与版本事实
```
