# OoT3D-Symbian

Route B 移植：把《塞尔达传说：时之笛 3D》（3DS）的 ARMv6K 代码按原位重定位、等长打补丁，
配合 Symbian HLE 运行时，在 Nokia 808 PureView（Symbian Belle FP2）上原生运行。

- 规格：[SPEC.md](./SPEC.md)
- Agent 指南：[AGENTS.md](./AGENTS.md)
- 文档：[docs/](./docs/README.md)
- [Nokia 808 真机试用包与验收步骤](./DEPLOY.md)

仓库里不包含任何游戏数据。游戏文件放在 Mac 的 `~/Developer/oot3d-local` 或服务器的 `/root/oot3d-local`，需要用户自己提供合法取得、
已解密的 CIA，再用 `tools/extract_cia.py` 解包。

```text
tools/          离线工具：解包、分析、补丁格式、着色器校验、陷阱日志汇总
runtime/        Symbian 运行时（symbian-platform SDK 项目）
eka2l1-patch/   EKA2L1 诊断补丁
scripts/        环境与模拟器脚本
tests/          工具单元测试
docs/           决策、进度、风险、环境与版本事实
```

## 触屏操作

横屏时，左侧摇杆控制移动，推得越远跑得越快。上方十字键支持斜向。右侧为 A、B、X、Y，
两边上角为 L、R。可用一只手指推摇杆，另一只按住 L 或动作键。

- 底部中央的三角形是 Start，可暂停。旁边的双栏图标是 Select。
- 左下双屏图标切换下屏。中间直接点游戏菜单，两侧保留 A、B、Start 和 Select。再点双屏图标返回。
- 右下眼睛图标收起或恢复虚拟按键。实体键仍可用，左软键切屏，右软键暂停。
- 手机音量键调节本次游戏的音量。默认两格（20%），零格静音。存档由游戏在 `E:\Private\E56EBA06\save\` 下创建。
