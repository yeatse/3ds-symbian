# OoT3D-Symbian

Route B 移植：把《塞尔达传说：时之笛 3D》（3DS）的 ARMv6K 代码按原位重定位、等长打补丁，
配合 Symbian HLE 运行时，在 Nokia 808 PureView（Symbian Belle FP2）上原生运行。

游戏已能在 808 上连续游玩，当前在优化复杂场景的帧率。

- [文档索引](./docs/README.md)，现状和开发流程见[开发主线](./docs/development.md)
- [在 808 上安装](./DEPLOY.md)
- [Agent 指南](./AGENTS.md)

仓库里不包含任何游戏数据。需要自己提供合法取得、已解密的 CIA，用 `tools/extract_cia.py` 解包到 `~/Developer/oot3d-local`。

```text
runtime/        Symbian 运行时（symbian-platform SDK 项目）
tools/          解包、静态分析、着色器校验、剖析和打包工具
tests/          工具、PICA 翻译和混音核心的测试
scripts/        环境、模拟器驱动和 808 打包
selftest/       平台自检程序
eka2l1-patch/   EKA2L1 诊断补丁
docs/           开发主线、bring-up、性能和参考资料
```

## 触屏操作

横屏时，左下摇杆控制移动，推得越远跑得越快；从左下空白处按下时摇杆会跟到手指下。右侧为 A、B、X、Y，
两边上角为 L、R，右下角的三角形是 Start。可用一只手指推摇杆，另一只按住 L 或动作键。

- 拨号键（或左软键）在三种布局间轮换：只显示上屏（默认）、只显示下屏、上下屏并排居中。显示下屏时直接点它操作游戏菜单。
- 按住 L 时可以体感瞄准：像方向盘一样左右转手机是左右看，把手机顶部向后仰是向上看（在游戏开启陀螺仪的瞄准视角下生效）。
- 左下眼睛图标收起或恢复虚拟按键。实体键仍可用，右软键暂停。
- 挂断键打开菜单：运行中切换帧率显示、性能日志和 CPU 采样，或退出游戏（退出要点两次）。再按挂断键、点面板外或点 Resume 回到游戏，菜单打开时游戏不暂停。
- 手机音量键调节本次游戏的音量。默认两格（20%），零格静音。存档由游戏在 `E:\Private\E56EBA06\save\` 下创建。
